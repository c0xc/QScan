/****************************************************************************
**
** Copyright (C) 2025 Philip Seeger (p@c0xc.net)
** This file is part of QScan.
**
** QScan is free software: you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation, either version 3 of the License, or
** (at your option) any later version.
**
** QScan is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with QScan. If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

//SANE isolation helper for AppImage mode
//
//When QScan runs as an AppImage, LD_LIBRARY_PATH includes bundled libs (OpenSSL,
//JPEG, TIFF). Host SANE backends loaded via dlopen (e.g. hpaio) transitively pull
//in host versions of those libs, which clash with the AppImage copies — causing
//silent backend failures and 0 devices returned.
//
//This helper runs in a separate process with sanitized LD_LIBRARY_PATH (AppImage
//paths stripped by the parent before launch). Host SANE backends load cleanly
//against their matching host libs, avoiding the conflict entirely.
//
//Output format (stdout): one device per line, tab-separated fields:
//  name\tvendor\tmodel\ttype
//
//Exit codes:
//  0  = success (0 or more devices on stdout)
//  10 = libsane.so.1 not found (dlopen failed)
//  11 = sane_init() failed
//  12 = sane_get_devices() failed

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

//SANE ABI types (stable since SANE 1.0, same as in scan_scanner_backend_sane.cpp)
typedef int SANE_Int;
typedef int SANE_Bool;
typedef const char *SANE_String_Const;
typedef void (*SANE_Auth_Callback)(SANE_String_Const, char *, char *);

typedef enum
{
    SANE_STATUS_GOOD = 0
} SANE_Status;

typedef struct
{
    SANE_String_Const name;
    SANE_String_Const vendor;
    SANE_String_Const model;
    SANE_String_Const type;
} SANE_Device;

//Resolved SANE function pointers
static SANE_Status (*fn_sane_init)(SANE_Int *, SANE_Auth_Callback);
static void (*fn_sane_exit)(void);
static SANE_Status (*fn_sane_get_devices)(const SANE_Device ***, SANE_Bool);

static const char *
safe(const char *s)
{
    return s ? s : "";
}

int
main(int argc, char *argv[])
{
    if (argc < 2 || strcmp(argv[1], "enumerate") != 0)
    {
        fprintf(stderr, "Usage: %s enumerate\n", argv[0]);
        return 1;
    }

    //Load libsane.so.1 at runtime
    dlerror();
    void *lib = dlopen("libsane.so.1", RTLD_NOW);
    if (!lib)
    {
        fprintf(stderr, "dlopen: %s\n", dlerror());
        return 10;
    }

    //Resolve required symbols
    *(void **)&fn_sane_init = dlsym(lib, "sane_init");
    *(void **)&fn_sane_exit = dlsym(lib, "sane_exit");
    *(void **)&fn_sane_get_devices = dlsym(lib, "sane_get_devices");

    if (!fn_sane_init || !fn_sane_exit || !fn_sane_get_devices)
    {
        fprintf(stderr, "dlsym: failed to resolve SANE symbols\n");
        dlclose(lib);
        return 10;
    }

    //Initialize SANE
    SANE_Int version = 0;
    SANE_Status status = fn_sane_init(&version, NULL);
    if (status != SANE_STATUS_GOOD)
    {
        fprintf(stderr, "sane_init: status %d\n", (int)status);
        dlclose(lib);
        return 11;
    }

    //Query devices
    const SANE_Device **device_list = NULL;
    status = fn_sane_get_devices(&device_list, 0);
    if (status != SANE_STATUS_GOOD)
    {
        fprintf(stderr, "sane_get_devices: status %d\n", (int)status);
        fn_sane_exit();
        dlclose(lib);
        return 12;
    }

    //Print device list to stdout
    if (device_list)
    {
        for (int i = 0; device_list[i]; i++)
        {
            const SANE_Device *d = device_list[i];
            printf("%s\t%s\t%s\t%s\n", safe(d->name), safe(d->vendor), safe(d->model), safe(d->type));
        }
    }

    fn_sane_exit();
    dlclose(lib);
    return 0;
}
