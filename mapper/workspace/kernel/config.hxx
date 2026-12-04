#pragma once
#include <cstdint>
#include <string>

/* kd2.cfg beside the executable: one key=value per line, ';' starts a comment.
 * Unknown keys are ignored so an old cfg never breaks a new build. */
namespace config
{
	std::wstring get( const wchar_t* name );
	bool get_bool( const wchar_t* name, bool fallback );
	uint32_t get_u32( const wchar_t* name, uint32_t fallback );
}
