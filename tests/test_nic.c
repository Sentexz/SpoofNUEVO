#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../app/nic.h"

static int Failures = 0;

static void Check(int condition, const char* name)
{
    printf("%s: %s\n", condition ? "PASS" : "FAIL", name);
    if (!condition)
        ++Failures;
}

static int valid_mac(const char* mac)
{
    int index;
    if (strlen(mac) != 12)
        return 0;
    for (index = 0; index < 12; ++index) {
        if (!((mac[index] >= '0' && mac[index] <= '9') ||
              (mac[index] >= 'A' && mac[index] <= 'F')))
            return 0;
    }
    return 1;
}

int main(void)
{
    static const char original[] = "001122334455";
    char mac[13];
    int index;

    for (index = 0; index < 256; ++index) {
        unsigned int first;
        rs_nic_generate_mac(original, mac);
        if (!valid_mac(mac) || strcmp(mac, original) == 0)
            break;
        first = (unsigned int)strtoul((char[3]){ mac[0], mac[1], 0 }, NULL, 16);
        /* Unicast is mandatory.  A vendor OUI is a universal address, so the
         * locally administered bit is expected clear. */
        if ((first & 0x01) != 0)
            break;
    }
    Check(index == 256, "generated MACs are valid unicast values");
    Check(strcmp(mac, original) != 0, "generated MAC differs from original");
    Check(RS_NIC_MAX >= 8, "NIC backup capacity supports multiple adapters");

    printf("NIC_TESTS_%s\n", Failures ? "FAILED" : "OK");
    return Failures ? 1 : 0;
}