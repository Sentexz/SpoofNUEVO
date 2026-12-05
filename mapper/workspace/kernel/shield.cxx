#include <impl/include.hxx>
#include <kernel/shield.hxx>
#include <dependencies/resource/shield.hxx>

#include <windows.h>
#include <bcrypt.h>
#include <string>
#include <sstream>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace
{
	HANDLE g_device = INVALID_HANDLE_VALUE;
	std::wstring g_service;
	std::wstring g_file;

	constexpr DWORD kIoctl = 0x96102014;
	constexpr DWORD kMagic = 0x444D4377; /* 'wCMD' */
	constexpr DWORD kSubCode = 0xF0016;
	constexpr size_t kHeaderLength = 0x58;

	std::wstring temp_directory( )
	{
		wchar_t buffer[ MAX_PATH ]{};
		if ( !GetTempPathW( MAX_PATH, buffer ) )
			return { };
		std::wstring path( buffer );
		while ( !path.empty( ) && ( path.back( ) == L'\\' || path.back( ) == L'/' ) )
			path.pop_back( );
		return path;
	}

	std::wstring random_service_name( )
	{
		BYTE random[ 8 ]{};
		if ( BCryptGenRandom( nullptr, random, sizeof( random ),
				BCRYPT_USE_SYSTEM_PREFERRED_RNG ) < 0 )
		{
			const ULONGLONG seed = GetTickCount64( ) ^ ( (ULONGLONG)GetCurrentThreadId( ) << 21 );
			memcpy( random, &seed, sizeof( seed ) );
		}
		static const wchar_t alphabet[ ] = L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
		std::wstring name;
		for ( BYTE value : random )
			name += alphabet[ value % ( _countof( alphabet ) - 1 ) ];
		return name;
	}

	bool write_file( const std::wstring& path, const uint8_t* data, size_t size )
	{
		HANDLE file = CreateFileW( path.c_str( ), GENERIC_WRITE, 0, nullptr,
			CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
		if ( file == INVALID_HANDLE_VALUE )
			return false;
		DWORD written = 0;
		const bool ok = WriteFile( file, data, ( DWORD )size, &written, nullptr )
			&& written == size;
		CloseHandle( file );
		return ok;
	}

	bool ioctl( bool is_write, uint64_t address, const void* in, void* out,
		uint32_t length )
	{
		if ( g_device == INVALID_HANDLE_VALUE || !length || length > 0x800 )
			return false;

		std::vector<uint8_t> buffer( kHeaderLength + length + 0x10, 0 );
		*( DWORD* )( buffer.data( ) + 0x00 ) = 0x58;
		*( DWORD* )( buffer.data( ) + 0x04 ) = kMagic;
		*( DWORD* )( buffer.data( ) + 0x08 ) = kSubCode;
		*( DWORD* )( buffer.data( ) + 0x40 ) = is_write ? 0u : 1u;
		*( DWORD* )( buffer.data( ) + 0x44 ) = length;
		*( uint64_t* )( buffer.data( ) + 0x48 ) = address;
		if ( is_write && in )
			memcpy( buffer.data( ) + 0x50, in, length );

		DWORD returned = 0;
		if ( !DeviceIoControl( g_device, kIoctl, buffer.data( ), kHeaderLength,
				buffer.data( ), ( DWORD )buffer.size( ), &returned, nullptr ) )
		{
			std::ostringstream stream;
			stream << skCrypt( "shield: ioctl failed, gle=" ) << std::hex << GetLastError( )
				<< skCrypt( " returned=" ) << returned;
			util::log_error( stream.str( ) );
			return false;
		}

		if ( !is_write && out )
			memcpy( out, buffer.data( ) + 0x50, length );
		return true;
	}
}

namespace shield
{
	bool is_running( )
	{
		const HANDLE device = CreateFileW( L"\\\\.\\EAZShield",
			GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
			FILE_ATTRIBUTE_NORMAL, nullptr );
		if ( device == INVALID_HANDLE_VALUE )
			return false;
		CloseHandle( device );
		return true;
	}

	bool load( )
	{
		if ( g_device != INVALID_HANDLE_VALUE )
			return true;

		const std::wstring directory = temp_directory( );
		if ( directory.empty( ) )
			return false;

		g_service = random_service_name( );
		g_file = directory + L"\\" + g_service + L".sys";
		DeleteFileW( g_file.c_str( ) );
		if ( !write_file( g_file, resource::shield, sizeof( resource::shield ) ) )
			return false;

		const std::wstring key_path =
			std::wstring( L"SYSTEM\\CurrentControlSet\\Services\\" ) + g_service;
		const std::wstring image = std::wstring( L"\\??\\" ) + g_file;
		HKEY handle = nullptr;
		if ( RegCreateKeyW( HKEY_LOCAL_MACHINE, key_path.c_str( ), &handle ) !=
			ERROR_SUCCESS ) {
			DeleteFileW( g_file.c_str( ) );
			return false;
		}
		const DWORD type = 1;
		const DWORD start = 3;
		RegSetKeyValueW( handle, nullptr, L"ImagePath", REG_EXPAND_SZ,
			image.c_str( ), ( DWORD )( image.size( ) * sizeof( wchar_t ) ) );
		RegSetKeyValueW( handle, nullptr, L"Type", REG_DWORD, &type,
			sizeof( type ) );
		RegSetKeyValueW( handle, nullptr, L"Start", REG_DWORD, &start,
			sizeof( start ) );
		RegSetKeyValueW( handle, nullptr, L"ErrorControl", REG_DWORD, &type,
			sizeof( type ) );
		RegCloseKey( handle );

		const std::wstring registry_path =
			std::wstring( L"\\Registry\\Machine\\" ) + key_path;
		UNICODE_STRING name{};
		RtlInitUnicodeString( &name, registry_path.c_str( ) );
		NTSTATUS status = nt::NtLoadDriver( &name );
		if ( !NT_SUCCESS( status ) ) {
			std::ostringstream stream;
			stream << skCrypt( "shield: NtLoadDriver 0x" ) << std::hex << status;
			util::log_error( stream.str( ) );
			DeleteFileW( g_file.c_str( ) );
			return false;
		}

		for ( int attempt = 0; attempt < 20; ++attempt ) {
			g_device = CreateFileW( L"\\\\.\\EAZShield",
				GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
				FILE_ATTRIBUTE_NORMAL, nullptr );
			if ( g_device != INVALID_HANDLE_VALUE )
				return true;
			Sleep( 100 );
		}

		util::log_error( skCrypt( "shield: \\\\.\\EAZShield did not open" ) );
		return false;
	}

	void unload( )
	{
		if ( g_device != INVALID_HANDLE_VALUE ) {
			CloseHandle( g_device );
			g_device = INVALID_HANDLE_VALUE;
		}
		if ( g_service.empty( ) )
			return;

		const std::wstring registry_path =
			std::wstring( L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\" ) +
			g_service;
		UNICODE_STRING name{};
		RtlInitUnicodeString( &name, registry_path.c_str( ) );
		nt::NtUnloadDriver( &name );

		const std::wstring key_path =
			std::wstring( L"SYSTEM\\CurrentControlSet\\Services\\" ) + g_service;
		RegDeleteTreeW( HKEY_LOCAL_MACHINE, key_path.c_str( ) );
		DeleteFileW( g_file.c_str( ) );
		g_service.clear( );
		g_file.clear( );
	}

	bool read_kernel( uint64_t address, void* buffer, uint32_t length )
	{
		return ioctl( false, address, nullptr, buffer, length );
	}

	bool write_kernel( uint64_t address, const void* buffer, uint32_t length )
	{
		return ioctl( true, address, buffer, nullptr, length );
	}

	bool write_dword( uint64_t address, uint32_t value )
	{
		return write_kernel( address, &value, sizeof( value ) );
	}

	bool read_dword( uint64_t address, uint32_t* value )
	{
		return read_kernel( address, value, sizeof( *value ) );
	}
}