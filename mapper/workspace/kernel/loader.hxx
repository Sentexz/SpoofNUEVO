#pragma once
#include <cstdint>
#include <string>
#include <vector>

/* Loads an unsigned kernel image as an ordinary service and unloads it again.
 *
 * This is what the DSE backend exists for: once Code Integrity is off the
 * image goes in through NtLoadDriver, so the kernel builds a normal module --
 * LDR entry, image section, driver object, DriverStart/DriverSize are all
 * created by the loader instead of being faked by a mapper.  Nothing is left
 * resident in pool. */
namespace loader
{
	bool load_image( const std::vector<uint8_t>& image );

	/* Delete the service key and the dropped file; the loaded image survives
	 * both.  Returns the NtUnloadDriver status when asked to unload. */
	NTSTATUS unload_image( bool unload_driver );

	/* Unload and remove the service this product uses, whatever process
	 * loaded it.  The service name is derived from the boot identity, so a
	 * previous run can be cleared before the image is loaded again -- this is
	 * what makes apply -> disable -> apply work without a reboot. */
	void unload_stale( );

	/* Opened with the derived name and probed with the derived key. */
	bool ready( );

	std::wstring service_name( );
	std::wstring image_path( );
}

