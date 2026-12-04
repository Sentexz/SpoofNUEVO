#include <impl/include.hxx>
#include <kernel/loader.hxx>
#include <kernel/config.hxx>
#include <kernel/rt_identity.hxx>
#include <protocol.h>

#include <fstream>
#include <sstream>

namespace
{
	std::wstring g_service;
	std::wstring g_path;

	std::wstring target_directory( )
	{
		wchar_t system[ MAX_PATH ]{};
		if ( config::get_bool( L"driver_dir_system", false )
			&& GetSystemDirectoryW( system, MAX_PATH ) )
			return std::wstring( system ) + L"\\drivers";

		wchar_t buffer[ MAX_PATH ]{};
		if ( !GetTempPathW( MAX_PATH, buffer ) )
			return { };
		std::wstring temporary( buffer );
		while ( !temporary.empty( ) && ( temporary.back( ) == L'\\' || temporary.back( ) == L'/' ) )
			temporary.pop_back( );
		return temporary;
	}

	bool write_file( const std::wstring& path, const std::vector<uint8_t>& data )
	{
		HANDLE file = CreateFileW( path.c_str( ), GENERIC_WRITE, 0, nullptr,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
		if ( file == INVALID_HANDLE_VALUE )
			return false;
		DWORD written = 0;
		const bool ok = WriteFile( file, data.data( ), (DWORD)data.size( ), &written, nullptr )
			&& written == data.size( );
		CloseHandle( file );
		return ok;
	}

	typedef NTSTATUS ( WINAPI* pfn_create )( PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES,
		PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG );
	typedef NTSTATUS ( WINAPI* pfn_ioctl )( HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK,
		ULONG, PVOID, ULONG, PVOID, ULONG );

	HANDLE open_device( )
	{
		HMODULE ntdll = GetModuleHandleW( L"ntdll.dll" );
		const auto create = ntdll
			? (pfn_create)GetProcAddress( ntdll, "NtCreateFile" ) : nullptr;
		if ( !create )
			return INVALID_HANDLE_VALUE;

		for ( ULONG attempt = 0; attempt < RT_ATTEMPTS; ++attempt )
		{
			const std::wstring path = rt_identity::object_name( L"\\Device\\", attempt );
			UNICODE_STRING name{};
			name.Buffer = (PWSTR)path.c_str( );
			name.Length = (USHORT)( path.size( ) * sizeof( wchar_t ) );
			name.MaximumLength = (USHORT)( name.Length + sizeof( wchar_t ) );

			OBJECT_ATTRIBUTES attributes{};
			InitializeObjectAttributes( &attributes, &name, 0, nullptr, nullptr );
			IO_STATUS_BLOCK status_block{};
			HANDLE handle = INVALID_HANDLE_VALUE;
			const NTSTATUS status = create( &handle, GENERIC_READ | GENERIC_WRITE,
				&attributes, &status_block, nullptr, 0,
				FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, 0, nullptr, 0 );
			if ( NT_SUCCESS( status ) && handle != INVALID_HANDLE_VALUE )
				return handle;
		}
		return INVALID_HANDLE_VALUE;
	}

	/* Authenticate with the standalone driver and verify its protocol version. */
	bool transport_answers( )
	{
		HANDLE device = open_device( );
		if ( device == INVALID_HANDLE_VALUE )
			return false;

		HMODULE ntdll = GetModuleHandleW( L"ntdll.dll" );
		const auto ioctl = ntdll
			? (pfn_ioctl)GetProcAddress( ntdll, "NtDeviceIoControlFile" ) : nullptr;
		if ( !ioctl )
		{
			CloseHandle( device );
			return false;
		}

		RS_PROBE_REQUEST packet{};
		packet.Key = rt_identity::session_key( );
		packet.Magic = RS_PROBE_MAGIC;

		RS_PROBE_REPLY reply{};
		IO_STATUS_BLOCK status_block{};
		const NTSTATUS status = ioctl( device, nullptr, nullptr, nullptr, &status_block,
			RT_OP_PROBE, &packet, sizeof( packet ), &reply, sizeof( reply ) );
		CloseHandle( device );
		return NT_SUCCESS( status )
			&& reply.Magic == RS_REPLY_MAGIC
			&& reply.Version == RS_PROTOCOL_VERSION;
	}
}

namespace loader
{
	std::wstring service_name( )
	{
		return g_service;
	}

	std::wstring image_path( )
	{
		return g_path;
	}

	bool load_image( const std::vector<uint8_t>& image )
	{
		const std::wstring directory = target_directory( );
		if ( directory.empty( ) || image.empty( ) )
			return false;

		g_service = rt_identity::stem( 0 );
		g_path = directory + L"\\" + g_service + L".sys";
		DeleteFileW( g_path.c_str( ) );
		if ( !write_file( g_path, image ) )
			return false;

		const std::wstring key = std::wstring( L"SYSTEM\\CurrentControlSet\\Services\\" ) + g_service;
		HKEY handle = nullptr;
		if ( RegCreateKeyW( HKEY_LOCAL_MACHINE, key.c_str( ), &handle ) != ERROR_SUCCESS )
			return false;

		const std::wstring image_name = std::wstring( L"\\??\\" ) + g_path;
		const DWORD one = 1;
		RegSetKeyValueW( handle, nullptr, L"ImagePath", REG_EXPAND_SZ, image_name.c_str( ),
			(DWORD)( image_name.size( ) * sizeof( wchar_t ) ) );
		RegSetKeyValueW( handle, nullptr, L"Type", REG_DWORD, &one, sizeof( one ) );
		RegCloseKey( handle );

		const std::wstring registry_path =
			std::wstring( L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\" ) + g_service;
		UNICODE_STRING name{};
		RtlInitUnicodeString( &name, registry_path.c_str( ) );
		const NTSTATUS status = nt::NtLoadDriver( &name );
		if ( !NT_SUCCESS( status ) )
		{
			{
				std::ostringstream stream;
				stream << skCrypt( "loader: NtLoadDriver 0x" ) << std::hex << status;
				util::log_error( stream.str( ) );
			}
			RegDeleteTreeW( HKEY_LOCAL_MACHINE, key.c_str( ) );
			DeleteFileW( g_path.c_str( ) );
			return false;
		}
		return true;
	}

	void unload_stale( )
	{
		const std::wstring service = rt_identity::stem( 0 );
		const std::wstring registry_path =
			std::wstring( L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\" ) + service;
		UNICODE_STRING name{};
		RtlInitUnicodeString( &name, registry_path.c_str( ) );
		const NTSTATUS status = nt::NtUnloadDriver( &name );

		{
			std::ostringstream stream;
			stream << skCrypt( "loader: stale unload 0x" ) << std::hex << status;
			util::log( stream.str( ) );
		}

		const std::wstring key =
			std::wstring( L"SYSTEM\\CurrentControlSet\\Services\\" ) + service;
		RegDeleteTreeW( HKEY_LOCAL_MACHINE, key.c_str( ) );

		const std::wstring directory = target_directory( );
		if ( !directory.empty( ) )
			DeleteFileW( ( directory + L"\\" + service + L".sys" ).c_str( ) );

		if ( g_service == service )
		{
			g_service.clear( );
			g_path.clear( );
		}
	}

	NTSTATUS unload_image( bool unload_driver )
	{
		NTSTATUS status = STATUS_SUCCESS;

		if ( unload_driver && !g_service.empty( ) )
		{
			const std::wstring registry_path =
				std::wstring( L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\" ) + g_service;
			UNICODE_STRING name{};
			RtlInitUnicodeString( &name, registry_path.c_str( ) );
			status = nt::NtUnloadDriver( &name );
		}

		if ( !g_service.empty( ) )
		{
			const std::wstring key =
				std::wstring( L"SYSTEM\\CurrentControlSet\\Services\\" ) + g_service;
			RegDeleteTreeW( HKEY_LOCAL_MACHINE, key.c_str( ) );
		}
		if ( !g_path.empty( ) )
			DeleteFileW( g_path.c_str( ) );
		return status;
	}
}

namespace loader
{
	bool ready( )
	{
		return transport_answers( );
	}
}
