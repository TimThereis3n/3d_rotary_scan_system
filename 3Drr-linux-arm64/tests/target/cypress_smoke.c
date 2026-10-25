/* Read-only target smoke check: initialize libusb, enumerate, then release.
 * The count includes all USB devices. It does not prove DLP communication. */
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include "CyUSBSerial.h"

_Static_assert(sizeof(UINT32) == 4, "Cypress UINT32 must be 32 bits");
_Static_assert(sizeof(BOOL) == 1, "Use the Linux SDK bool ABI");

int main(void)
{
    UINT8 count = 0;
    CY_RETURN_STATUS status = CyLibraryInit();
    printf("CyLibraryInit=%d\n", (int)status);
    if (status != CY_SUCCESS)
        return 1;

    status = CyGetListofDevices(&count);
    printf("CyGetListofDevices=%d total_usb_devices=%u\n",
        (int)status, (unsigned)count);
    printf("ABI BOOL=%zu CY_I2C_CONFIG=%zu CY_I2C_DATA_CONFIG=%zu\n",
        sizeof(BOOL), sizeof(CY_I2C_CONFIG), sizeof(CY_I2C_DATA_CONFIG));
    CY_RETURN_STATUS exit_status = CyLibraryExit();
    printf("CyLibraryExit=%d\n", (int)exit_status);
    return status == CY_SUCCESS && exit_status == CY_SUCCESS ? 0 : 1;
}
