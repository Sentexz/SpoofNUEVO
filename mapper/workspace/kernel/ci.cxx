#include <impl/include.hxx>
#include <kernel/ci.hxx>
#include <kernel/config.hxx>

#include <vector>

namespace
{
	constexpr uint8_t  kEnableSequence[ ] = { 0x83, 0xC8, 0x06 };   /* or eax,6 */
	constexpr uint8_t  kStoreOpcode = 0x05;                         /* mov [rip+d],eax via 89 05 */
	constexpr size_t   kStoreSearchWindow = 0x40;

	std::vector<uint8_t> read_system_file( const wchar_t* name )
	{
		wchar_t directory[ MAX_PATH ]{};
		const UINT length = GetSystemDirectoryW( directory, MAX_PATH );
		if ( !length || length >= MAX_PATH )
			return { };

		const std::wstring path = std::wstring( directory ) + L"\\" + name;
		HANDLE file = CreateFileW( path.c_str( ), GENERIC_READ, FILE_SHARE_READ, nullptr,
			OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
		if ( file == INVALID_HANDLE_VALUE )
			return { };

		LARGE_INTEGER size{};
		if ( !GetFileSizeEx( file, &size ) || size.QuadPart <= 0 || size.QuadPart > 0x4000000 )
		{
			CloseHandle( file );
			return { };
		}

		std::vector<uint8_t> data( (size_t)size.QuadPart );
		DWORD read = 0;
		const bool ok = ReadFile( file, data.data( ), (DWORD)data.size( ), &read, nullptr );
		CloseHandle( file );
		if ( !ok || read != data.size( ) )
			return { };
		return data;
	}

	struct section
	{
		char     name[ 9 ];
		uint32_t virtual_address;
		uint32_t virtual_size;
		uint32_t raw_pointer;
		uint32_t raw_size;
		uint32_t characteristics;
	};

	bool parse_sections( const std::vector<uint8_t>& image, std::vector<section>& out )
	{
		if ( image.size( ) < 0x40 )
			return false;
		const uint32_t nt = *(const uint32_t*)( image.data( ) + 0x3C );
		if ( nt + 0x18 > image.size( ) || memcmp( image.data( ) + nt, "PE\0\0", 4 ) != 0 )
			return false;

		const uint16_t count = *(const uint16_t*)( image.data( ) + nt + 6 );
		const uint16_t optional_size = *(const uint16_t*)( image.data( ) + nt + 20 );
		size_t offset = nt + 24 + optional_size;
		if ( count == 0 || count > 96 || offset + (size_t)count * 40 > image.size( ) )
			return false;

		for ( uint16_t i = 0; i < count; ++i, offset += 40 )
		{
			section current{};
			memcpy( current.name, image.data( ) + offset, 8 );
			memcpy( &current.virtual_size, image.data( ) + offset + 8, 4 );
			memcpy( &current.virtual_address, image.data( ) + offset + 12, 4 );
			memcpy( &current.raw_size, image.data( ) + offset + 16, 4 );
			memcpy( &current.raw_pointer, image.data( ) + offset + 20, 4 );
			memcpy( &current.characteristics, image.data( ) + offset + 36, 4 );
			out.push_back( current );
		}
		return true;
	}

	const section* owner_of( const std::vector<section>& sections, uint32_t rva )
	{
		for ( const auto& current : sections )
		{
			const uint32_t span = current.virtual_size > current.raw_size
				? current.virtual_size : current.raw_size;
			if ( rva >= current.virtual_address && rva < current.virtual_address + span )
				return &current;
		}
		return nullptr;
	}

	/* File offsets and RVAs differ whenever a section's raw pointer differs
	 * from its virtual address, which is the case for the paged sections. */
	bool offset_to_rva( const std::vector<section>& sections, size_t offset, uint32_t* rva )
	{
		for ( const auto& current : sections )
		{
			if ( offset >= current.raw_pointer && offset < (size_t)current.raw_pointer + current.raw_size )
			{
				*rva = current.virtual_address + (uint32_t)( offset - current.raw_pointer );
				return true;
			}
		}
		return false;
	}

	bool section_holds_code( const section& current )
	{
		return ( current.characteristics & IMAGE_SCN_MEM_EXECUTE ) != 0;
	}

	bool section_is_writable( const section& current )
	{
		return ( current.characteristics & IMAGE_SCN_MEM_WRITE ) != 0
			&& ( current.characteristics & IMAGE_SCN_MEM_EXECUTE ) == 0;
	}

	bool rva_to_offset( const std::vector<section>& sections, uint32_t rva, size_t* offset )
	{
		for ( const auto& current : sections )
		{
			if ( rva >= current.virtual_address
				&& rva < current.virtual_address + current.raw_size )
			{
				*offset = current.raw_pointer + ( rva - current.virtual_address );
				return true;
			}
		}
		return false;
	}

	const section* find_section( const std::vector<section>& sections, const char* name )
	{
		for ( const auto& current : sections )
		{
			if ( _stricmp( current.name, name ) == 0 )
				return &current;
		}
		return nullptr;
	}

	/* Locate an exported function's RVA from the PE export directory. */
	bool find_export( const std::vector<uint8_t>& image, const std::vector<section>& sections,
		const char* wanted, uint32_t* function_rva )
	{
		const uint32_t nt = *(const uint32_t*)( image.data( ) + 0x3C );
		if ( nt + 0x18 + 0x70 + 8 > image.size( ) )
			return false;
		if ( memcmp( image.data( ) + nt, "PE\0\0", 4 ) != 0 )
			return false;
		const uint16_t magic = *(const uint16_t*)( image.data( ) + nt + 24 );
		if ( magic != 0x20B )
			return false;

		const uint32_t directory_rva = *(const uint32_t*)( image.data( ) + nt + 24 + 112 );
		if ( !directory_rva )
			return false;

		size_t directory = 0;
		if ( !rva_to_offset( sections, directory_rva, &directory ) )
			return false;
		if ( directory + 40 > image.size( ) )
			return false;

		const uint32_t name_count = *(const uint32_t*)( image.data( ) + directory + 24 );
		const uint32_t functions = *(const uint32_t*)( image.data( ) + directory + 28 );
		const uint32_t names = *(const uint32_t*)( image.data( ) + directory + 32 );
		const uint32_t ordinals = *(const uint32_t*)( image.data( ) + directory + 36 );
		if ( name_count > 0x2000 )
			return false;

		size_t names_offset = 0;
		size_t ordinals_offset = 0;
		size_t functions_offset = 0;
		if ( !rva_to_offset( sections, names, &names_offset )
			|| !rva_to_offset( sections, ordinals, &ordinals_offset )
			|| !rva_to_offset( sections, functions, &functions_offset ) )
			return false;

		for ( uint32_t i = 0; i < name_count; ++i )
		{
			const uint32_t name_rva = *(const uint32_t*)( image.data( ) + names_offset + i * 4 );
			size_t name_offset = 0;
			if ( !rva_to_offset( sections, name_rva, &name_offset ) )
				continue;
			if ( name_offset >= image.size( ) )
				continue;
			if ( strcmp( (const char*)( image.data( ) + name_offset ), wanted ) != 0 )
				continue;

			const uint16_t index = *(const uint16_t*)( image.data( ) + ordinals_offset + i * 2 );
			*function_rva = *(const uint32_t*)( image.data( ) + functions_offset + index * 4 );
			return *function_rva != 0;
		}
		return false;
	}

	/* mov [rip+disp32], reg32 (89 /r) and mov [rip+disp32], r8d..r15d (44 89 /r). */
	bool rip_store( const uint8_t* code, size_t remaining, size_t* length, int32_t* displacement )
	{
		static const uint8_t regs[ ] = { 0x05, 0x0D, 0x15, 0x1D, 0x25, 0x2D, 0x35, 0x3D };
		auto is_reg = [ & ]( uint8_t value ) -> bool
		{
			for ( uint8_t candidate : regs )
				if ( value == candidate )
					return true;
			return false;
		};

		if ( remaining >= 6 && code[ 0 ] == 0x89 && is_reg( code[ 1 ] ) )
		{
			*length = 6;
			*displacement = *(const int32_t*)( code + 2 );
			return true;
		}
		if ( remaining >= 7 && code[ 0 ] == 0x44 && code[ 1 ] == 0x89 && is_reg( code[ 2 ] ) )
		{
			*length = 7;
			*displacement = *(const int32_t*)( code + 3 );
			return true;
		}
		return false;
	}


	uint64_t module_base( const char* image_name )
	{
		void* buffer = nullptr;
		DWORD size = 0;
		NTSTATUS status = NtQuerySystemInformation(
			( SYSTEM_INFORMATION_CLASS )nt::SystemModuleInformation, buffer, size, &size );

		while ( status == STATUS_INFO_LENGTH_MISMATCH )
		{
			if ( buffer )
				VirtualFree( buffer, 0, MEM_RELEASE );
			buffer = VirtualAlloc( nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE );
			status = NtQuerySystemInformation(
				( SYSTEM_INFORMATION_CLASS )nt::SystemModuleInformation, buffer, size, &size );
		}

		if ( !NT_SUCCESS( status ) || !buffer )
		{
			if ( buffer )
				VirtualFree( buffer, 0, MEM_RELEASE );
			return 0;
		}

		const auto modules = ( nt::PRTL_PROCESS_MODULES )buffer;
		uint64_t found = 0;
		for ( auto i = 0u; i < modules->NumberOfModules; ++i )
		{
			const char* name = (const char*)modules->Modules[ i ].FullPathName
				+ modules->Modules[ i ].OffsetToFileName;
			if ( _stricmp( name, image_name ) == 0 )
			{
				found = (uint64_t)modules->Modules[ i ].ImageBase;
				break;
			}
		}

		VirtualFree( buffer, 0, MEM_RELEASE );
		return found;
	}

	/* Windows 10 has no CiPolicy section.  The option dword is assembled by
	 * CiInitialize as a read-modify-write on a .data global:
	 *     mov eax, [rip+d1] / or eax, imm / mov [rip+d2], eax
	 * with d1 and d2 resolving to the same address.  Follow that shape and
	 * only accept targets whose on-disk value is small enough to be options. */
	uint64_t locate_rmw_options( const std::vector<uint8_t>& image,
		const std::vector<section>& sections )
	{
		for ( size_t i = 0; i + 0x20 < image.size( ); ++i )
		{
			if ( image[ i ] != 0x8B || image[ i + 1 ] != 0x05 )
				continue;

			uint32_t here = 0;
			if ( !offset_to_rva( sections, i, &here ) )
				continue;
			const section* code = owner_of( sections, here );
			if ( !code || !section_holds_code( *code ) )
				continue;

			uint32_t read_next = 0;
			if ( !offset_to_rva( sections, i + 6, &read_next ) )
				continue;
			const uint64_t target =
				( uint64_t )( ( int64_t )read_next + *(const int32_t*)( image.data( ) + i + 2 ) );
			if ( target > 0xFFFFFFFFull )
				continue;

			const section* data = owner_of( sections, (uint32_t)target );
			if ( !data || !section_is_writable( *data ) )
				continue;

			size_t data_offset = 0;
			if ( !rva_to_offset( sections, (uint32_t)target, &data_offset ) )
				continue;
			if ( data_offset + 4 > image.size( ) )
				continue;
			/* Retail options are a handful of bits. */
			if ( *(const uint32_t*)( image.data( ) + data_offset ) > 0x1000u )
				continue;

			bool saw_or = false;
			const size_t window = min( i + 0x18, image.size( ) - 6 );
			for ( size_t j = i + 6; j < window; ++j )
			{
				if ( image[ j ] == 0x83 && image[ j + 1 ] == 0xC8 )
					saw_or = true;
				if ( image[ j ] != 0x89 || image[ j + 1 ] != 0x05 )
					continue;

				uint32_t store_next = 0;
				if ( !offset_to_rva( sections, j + 6, &store_next ) )
					continue;
				const uint64_t store_target = ( uint64_t )( ( int64_t )store_next
					+ *(const int32_t*)( image.data( ) + j + 2 ) );
				if ( store_target != target || !saw_or )
					continue;

				const uint64_t base = module_base( "ci.dll" );
				if ( !base )
					return 0;
				return base + target;
			}
		}
		return 0;
	}
}

namespace ci
{
	uint64_t locate_options( )
	{
		const std::vector<uint8_t> image = read_system_file( L"ci.dll" );
		if ( image.empty( ) )
			return 0;

		std::vector<section> sections;
		if ( !parse_sections( image, sections ) )
			return 0;

		uint32_t options_rva = 0;

		for ( size_t i = 0; i + sizeof( kEnableSequence ) < image.size( ); ++i )
		{
			if ( memcmp( image.data( ) + i, kEnableSequence, sizeof( kEnableSequence ) ) != 0 )
				continue;

			uint32_t here = 0;
			if ( !offset_to_rva( sections, i, &here ) )
				continue;

			const section* code = owner_of( sections, here );
			if ( !code || !section_holds_code( *code ) )
				continue;

			/* Look for "mov dword ptr [rip+d],eax" just after the enable. */
			const size_t limit = min( i + kStoreSearchWindow, image.size( ) - 6 );
			for ( size_t j = i; j < limit; ++j )
			{
				if ( image[ j ] != 0x89 || image[ j + 1 ] != kStoreOpcode )
					continue;

				const int32_t displacement = *(const int32_t*)( image.data( ) + j + 2 );

				uint32_t next = 0;
				if ( !offset_to_rva( sections, j + 6, &next ) )
					continue;

				const uint64_t target = (uint64_t)next + displacement;
				if ( target > 0xFFFFFFFFull )
					continue;

				const section* data = owner_of( sections, (uint32_t)target );
				if ( !data || !section_is_writable( *data ) )
					continue;

				options_rva = (uint32_t)target;
				break;
			}
			if ( options_rva )
				break;
		}

		if ( !options_rva )
			return 0;

		const uint64_t base = module_base( "ci.dll" );
		if ( !base )
			return 0;
		return base + options_rva;
	}

	bool locate_policy( region* out )
	{
		if ( !out )
			return false;
		out->base = 0;
		out->size = 0;

		const std::vector<uint8_t> image = read_system_file( L"ci.dll" );
		if ( image.empty( ) )
			return false;

		std::vector<section> sections;
		if ( !parse_sections( image, sections ) )
			return false;

		const section* policy = nullptr;
		for ( const auto& current : sections )
		{
			if ( _stricmp( current.name, "CiPolicy" ) == 0 )
			{
				policy = &current;
				break;
			}
		}
		if ( !policy || !section_is_writable( *policy ) )
			return false;

		const uint64_t base = module_base( "ci.dll" );
		if ( !base )
			return false;

		out->base = base + policy->virtual_address;
		out->size = policy->virtual_size ? policy->virtual_size : policy->raw_size;
		return out->size >= 4;
	}

	uint64_t locate_boot_options( )
	{
		const std::vector<uint8_t> image = read_system_file( L"ci.dll" );
		if ( image.empty( ) )
			return 0;

		std::vector<section> sections;
		if ( !parse_sections( image, sections ) )
			return 0;

		const section* policy = find_section( sections, "CiPolicy" );
		if ( !policy )
		{
			/* Windows 10 keeps the option dword in .data. */
			const uint64_t found = locate_rmw_options( image, sections );
			return found ? found : locate_options( );
		}

		uint32_t initialize_rva = 0;
		if ( !find_export( image, sections, "CiInitialize", &initialize_rva ) )
			return locate_rmw_options( image, sections );

		size_t start = 0;
		if ( !rva_to_offset( sections, initialize_rva, &start ) )
			return locate_rmw_options( image, sections );

		/* The exported entry is a thin wrapper that calls the real body, so
		 * the store can be a few KB past the export.  Scan to the end of the
		 * containing code section instead of a fixed window. */
		const section* code = owner_of( sections, initialize_rva );
		const size_t section_end = code
			? ( size_t )code->raw_pointer + code->raw_size
			: image.size( );
		const size_t limit = section_end < image.size( ) ? section_end : image.size( );
		for ( size_t i = start; i + 6 <= limit; ++i )
		{
			size_t length = 0;
			int32_t displacement = 0;
			if ( !rip_store( image.data( ) + i, limit - i, &length, &displacement ) )
				continue;

			uint32_t next = 0;
			if ( !offset_to_rva( sections, i + length, &next ) )
				continue;

			const uint64_t target = ( uint64_t )( int64_t )( ( int64_t )next + displacement );
			if ( target < policy->virtual_address
				|| target + 4 > policy->virtual_address + policy->virtual_size )
				continue;

			const uint64_t base = module_base( "ci.dll" );
			if ( !base )
				return 0;
			return base + target;
		}
		return locate_rmw_options( image, sections );
	}

	uint32_t restore_value( )
	{
		const std::wstring configured = config::get( L"ci_options_restore" );
		if ( configured.empty( ) )
			return 0x16;
		if ( _wcsicmp( configured.c_str( ), L"none" ) == 0 )
			return 0xFFFFFFFFu;
		return (uint32_t)wcstoul( configured.c_str( ), nullptr, 0 );
	}
}