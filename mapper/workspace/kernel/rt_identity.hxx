#pragma once
#include <cstdint>
#include <string>
#include <identity.h>
#include <nt/nt.hxx>

/* Runtime identity shared by the standalone FeloniousSpoofer driver and mapper.
 * The boot id is the only runtime input, so the key is deterministic per boot. */
namespace rt_identity
{
	inline ULONG mix(ULONG value)
	{
		ULONGLONG z = (ULONGLONG)value + 0x9E3779B97F4A7C15ULL;
		z = ( z ^ ( z >> 30 ) ) * 0xBF58476D1CE4E5B9ULL;
		z = ( z ^ ( z >> 27 ) ) * 0x94D049BB133111EBULL;
		z ^= z >> 31;
		return (ULONG)( z ^ ( z >> 32 ) ) ^ RT_ID_SEED;
	}

	inline uint32_t boot_id( )
	{
		HKEY key = nullptr;
		DWORD value = 0, size = sizeof( value ), type = 0;
		if ( RegOpenKeyExW( HKEY_LOCAL_MACHINE,
				 L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management\\PrefetchParameters",
				 0, KEY_READ, &key ) == ERROR_SUCCESS && key )
		{
			RegQueryValueExW( key, L"BootId", nullptr, &type, ( LPBYTE )&value, &size );
			RegCloseKey( key );
		}
		return value;
	}

	inline ULONG session_key( )
	{
		const uint32_t boot = boot_id( );
		if ( !boot )
			return 0x52C19E47UL;
		const ULONG key = mix( boot ^ RT_KEY_SALT );
		return key ? key : 0x52C19E47UL;
	}

	inline std::wstring stem( ULONG attempt )
	{
		std::wstring name = L"FeloniousSpooferG25";
		if ( attempt )
			name += std::to_wstring( attempt );
		return name;
	}

	/* "\\Device\\FeloniousSpoofer", with a decimal attempt suffix when nonzero. */
	inline std::wstring object_name( const wchar_t* prefix, ULONG attempt )
	{
		return std::wstring( prefix ) + stem( attempt );
	}
}
