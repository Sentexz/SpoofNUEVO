#include <impl/include.hxx>
#include <kernel/config.hxx>

#include <cctype>
#include <cwchar>
#include <fstream>
#include <map>

namespace
{
	std::wstring config_path( )
	{
		wchar_t path[ MAX_PATH ]{};
		if ( !GetModuleFileNameW( nullptr, path, MAX_PATH ) )
			return { };
		std::wstring directory( path );
		const size_t slash = directory.find_last_of( L"\\/" );
		if ( slash == std::wstring::npos )
			return { };
		directory.resize( slash + 1 );
		return directory + L"kd2.cfg";
	}

	const std::map<std::wstring, std::wstring>& values( )
	{
		static const std::map<std::wstring, std::wstring> loaded = []( ) {
			std::map<std::wstring, std::wstring> out;
			std::ifstream file( config_path( ) );
			if ( !file )
				return out;

			std::string line;
			while ( std::getline( file, line ) )
			{
				const size_t comment = line.find( ';' );
				if ( comment != std::string::npos )
					line.resize( comment );
				const size_t equals = line.find( '=' );
				if ( equals == std::string::npos )
					continue;
				std::string key = line.substr( 0, equals );
				std::string value = line.substr( equals + 1 );
				const auto trim = []( std::string& text ) {
					while ( !text.empty( ) && isspace( (unsigned char)text.front( ) ) )
						text.erase( text.begin( ) );
					while ( !text.empty( ) && isspace( (unsigned char)text.back( ) ) )
						text.pop_back( );
				};
				trim( key );
				trim( value );
				if ( !key.empty( ) )
					out[ std::wstring( key.begin( ), key.end( ) ) ] = std::wstring( value.begin( ), value.end( ) );
			}
			return out;
		}( );
		return loaded;
	}
}

namespace config
{
	std::wstring get( const wchar_t* name )
	{
		const auto& all = values( );
		const auto found = all.find( name );
		return found == all.end( ) ? std::wstring( ) : found->second;
	}

	bool get_bool( const wchar_t* name, bool fallback )
	{
		const std::wstring value = get( name );
		if ( value.empty( ) )
			return fallback;
		return value != L"0" && _wcsicmp( value.c_str( ), L"false" ) != 0;
	}

	uint32_t get_u32( const wchar_t* name, uint32_t fallback )
	{
		const std::wstring value = get( name );
		if ( value.empty( ) )
			return fallback;
		return (uint32_t)wcstoul( value.c_str( ), nullptr, 0 );
	}
}

