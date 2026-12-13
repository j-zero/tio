/*
 * tio - a serial device I/O tool
 *
 * Serial ports on Windows (Cygwin, MSYS2): the ports Windows knows, with
 * the names it shows in the Device Manager.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifdef __CYGWIN__

/* Windows 7 and later, for SetupDiGetDevicePropertyW */
#define _WIN32_WINNT 0x0601
#define WINVER 0x0601

#include <stdio.h>
#include <string.h>
#include <glib.h>
#include <windows.h>
#include <initguid.h>
#include <devguid.h>
#include <devpropdef.h>
#include <setupapi.h>
#include "winports.h"

/* Windows knows its serial ports, with names such as "USB-SERIAL CH340
 * (COM3)", in the device class Ports; COMn is /dev/ttyS(n-1) here. */

static char *registry_string(HKEY key, const wchar_t *value)
{
    wchar_t buffer[256];
    DWORD size = sizeof(buffer) - sizeof(wchar_t), type;

    if (RegQueryValueExW(key, value, NULL, &type, (BYTE *) buffer, &size) != ERROR_SUCCESS || type != REG_SZ)
    {
        return NULL;
    }
    buffer[size / sizeof(wchar_t)] = 0;
    return g_utf16_to_utf8((const gunichar2 *) buffer, -1, NULL, NULL, NULL);
}

static char *device_string(HDEVINFO set, SP_DEVINFO_DATA *data, DWORD property)
{
    wchar_t buffer[512];
    DWORD type;

    if (!SetupDiGetDeviceRegistryPropertyW(set, data, property, &type, (BYTE *) buffer,
                                           sizeof(buffer) - sizeof(wchar_t), NULL))
    {
        return NULL;
    }
    buffer[G_N_ELEMENTS(buffer) - 1] = 0;
    return g_utf16_to_utf8((const gunichar2 *) buffer, -1, NULL, NULL, NULL);
}

/* Seconds since the device last arrived, from Windows 8 on; 0 if not known. */
static double device_age(HDEVINFO set, SP_DEVINFO_DATA *data, double now)
{
    static const DEVPROPKEY last_arrival =
    {
        { 0x83da6326, 0x97a6, 0x4088, { 0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29 } }, 102
    };
    DEVPROPTYPE type;
    FILETIME time;

    if (!SetupDiGetDevicePropertyW(set, data, &last_arrival, &type, (BYTE *) &time, sizeof(time), NULL, 0)
        || type != DEVPROP_TYPE_FILETIME)
    {
        return 0;
    }
    /* 100 ns steps since 1601 to seconds since 1970. */
    double seconds = (((guint64) time.dwHighDateTime << 32) | time.dwLowDateTime) / 1e7 - 11644473600.0;
    return MAX(now - seconds, 0);
}

GList *windows_serial_ports(void)
{
    GList *list = NULL;
    HDEVINFO set;
    SP_DEVINFO_DATA data = { .cbSize = sizeof(SP_DEVINFO_DATA) };
    double now = g_get_real_time() / 1e6;

    set = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, NULL, NULL, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE)
    {
        return NULL;
    }

    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &data); i++)
    {
        HKEY key = SetupDiOpenDevRegKey(set, &data, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        char *port;
        unsigned int number;

        if (key == INVALID_HANDLE_VALUE)
        {
            continue;
        }
        port = registry_string(key, L"PortName");
        RegCloseKey(key);

        /* Printer ports (LPT) are in the same class. */
        if (port == NULL || sscanf(port, "COM%u", &number) != 1 || number == 0)
        {
            g_free(port);
            continue;
        }

        device_t *device = g_new0(device_t, 1);
        char *friendly = device_string(set, &data, SPDRP_FRIENDLYNAME);
        char *service = device_string(set, &data, SPDRP_SERVICE);
        char *maker = device_string(set, &data, SPDRP_MFG);
        char *hardware = device_string(set, &data, SPDRP_HARDWAREID);
        char *instance = NULL;
        wchar_t id[512];
        GString *info = g_string_new(port);
        char *suffix;
        unsigned int vid, pid;

        device->path = g_strdup_printf("/dev/ttyS%u", number - 1);
        device->name = port;
        device->tid = g_strdup("");
        device->uptime = device_age(set, &data, now);
        device->driver = g_strdup(service ? service : "");

        /* "USB-SERIAL CH340 (COM3)" without " (COM3)" */
        suffix = friendly ? g_strrstr(friendly, " (COM") : NULL;
        if (suffix)
        {
            *suffix = 0;
        }
        device->description = g_strdup(friendly ? friendly : "serial port");

        if (maker && maker[0] && maker[0] != '(')
        {
            g_string_append_printf(info, " \xc2\xb7 %s", maker);
        }
        if (hardware && (sscanf(hardware, "USB\\VID_%4x&PID_%4x", &vid, &pid) == 2
                         || sscanf(hardware, "FTDIBUS\\VID_%4x+PID_%4x", &vid, &pid) == 2))
        {
            g_string_append_printf(info, " \xc2\xb7 USB %04x:%04x", vid, pid);
        }
        if (SetupDiGetDeviceInstanceIdW(set, &data, id, G_N_ELEMENTS(id), NULL))
        {
            instance = g_utf16_to_utf8((const gunichar2 *) id, -1, NULL, NULL, NULL);
        }
        /* USB\VID_0403&PID_6001\A50285BI: the last part is the serial
         * number, unless Windows made one up (it has an &). */
        if (instance && g_str_has_prefix(instance, "USB\\"))
        {
            const char *serial = strrchr(instance, '\\') + 1;
            if (strchr(serial, '&') == NULL)
            {
                g_string_append_printf(info, " \xc2\xb7 S/N %s", serial);
            }
        }
        device->info = g_string_free(info, false);

        g_free(friendly);
        g_free(service);
        g_free(maker);
        g_free(hardware);
        g_free(instance);

        list = g_list_append(list, device);
    }
    SetupDiDestroyDeviceInfoList(set);
    return list;
}


#endif
