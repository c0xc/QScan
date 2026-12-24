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

#include <algorithm>
#include <atomic>
#include <cstring>
#include <dlfcn.h>
#include <errno.h>
#include <memory>
#include <poll.h>
#include <strings.h>

#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QThread>
#include <QFileInfo>
#include <QImage>
#include <QProcess>

#include "core/classlogger.hpp"
#include "processing/blank_page_detector.hpp"
#include "processing/page_renderer.hpp"
#include "scan/document_size.hpp"
#include "scan/scan_device_info.hpp"
#include "scan/scanner_backend.hpp"

//SANE ABI type definitions (stable since SANE 1.0)
//Defined inline so the binary has no link-time or compile-time dependency on sane-devel.
//At runtime, libsane.so.1 is loaded via dlopen and all function calls go through resolved
//pointers. If libsane is absent, the app starts normally — camera/eSCL/import/export work.
//
//In AppImage mode, SANE enumeration runs through a helper process (qscan-sane-helper) with
//sanitized LD_LIBRARY_PATH so host SANE backends load against their own host libs instead
//of AppImage-bundled OpenSSL/JPEG/TIFF. Scanning still uses in-process dlopen with the
//LD_LIBRARY_PATH workaround (enterSaneEnvIfNeeded).

typedef int SANE_Bool;
typedef int SANE_Int;
typedef int SANE_Fixed;
typedef int SANE_Word;
typedef char SANE_Char;
typedef const SANE_Char *SANE_String_Const;
typedef SANE_Char *SANE_String;
typedef unsigned char SANE_Byte;
typedef void *SANE_Handle;

#define SANE_FALSE 0
#define SANE_TRUE  1

typedef enum
{
    SANE_STATUS_GOOD = 0, SANE_STATUS_UNSUPPORTED, SANE_STATUS_CANCELLED,
    SANE_STATUS_DEVICE_BUSY, SANE_STATUS_INVAL, SANE_STATUS_EOF,
    SANE_STATUS_JAMMED, SANE_STATUS_NO_DOCS, SANE_STATUS_COVER_OPEN,
    SANE_STATUS_IO_ERROR, SANE_STATUS_NO_MEM, SANE_STATUS_ACCESS_DENIED
} SANE_Status;

typedef enum
{
    SANE_TYPE_BOOL = 0, SANE_TYPE_INT, SANE_TYPE_FIXED,
    SANE_TYPE_STRING, SANE_TYPE_BUTTON, SANE_TYPE_GROUP
} SANE_Value_Type;

typedef enum
{
    SANE_UNIT_NONE = 0, SANE_UNIT_PIXEL, SANE_UNIT_BIT,
    SANE_UNIT_MM, SANE_UNIT_DPI, SANE_UNIT_PERCENT, SANE_UNIT_MICROSECOND
} SANE_Unit;

typedef enum
{
    SANE_CONSTRAINT_NONE = 0, SANE_CONSTRAINT_RANGE,
    SANE_CONSTRAINT_WORD_LIST, SANE_CONSTRAINT_STRING_LIST
} SANE_Constraint_Type;

typedef enum
{
    SANE_ACTION_GET_VALUE = 0, SANE_ACTION_SET_VALUE, SANE_ACTION_SET_AUTO
} SANE_Action;

typedef enum
{
    SANE_FRAME_GRAY = 0, SANE_FRAME_RGB,
    SANE_FRAME_RED, SANE_FRAME_GREEN, SANE_FRAME_BLUE
} SANE_Frame;

typedef void (*SANE_Auth_Callback)(SANE_String_Const, SANE_Char *, SANE_Char *);

typedef struct { SANE_Word min; SANE_Word max; SANE_Word quant; } SANE_Range;

typedef struct
{
    SANE_String_Const name;
    SANE_String_Const title;
    SANE_String_Const desc;
    SANE_Value_Type type;
    SANE_Unit unit;
    SANE_Int size;
    SANE_Int cap;
    SANE_Constraint_Type constraint_type;
    union
    {
        const SANE_String_Const *string_list;
        const SANE_Word *word_list;
        const SANE_Range *range;
    } constraint;
} SANE_Option_Descriptor;

typedef struct
{
    SANE_String_Const name;
    SANE_String_Const vendor;
    SANE_String_Const model;
    SANE_String_Const type;
} SANE_Device;

typedef struct
{
    SANE_Frame format;
    SANE_Bool last_frame;
    SANE_Int bytes_per_line;
    SANE_Int pixels_per_line;
    SANE_Int lines;
    SANE_Int depth;
} SANE_Parameters;

#define SANE_CAP_SOFT_SELECT  1
#define SANE_CAP_INACTIVE    32

#define SANE_FIXED_SCALE_SHIFT 16
#define SANE_FIX(v)    ((SANE_Fixed)((v) * (1 << SANE_FIXED_SCALE_SHIFT)))
#define SANE_UNFIX(v)  ((double)(v) / (1 << SANE_FIXED_SCALE_SHIFT))

#define SANE_VERSION_MAJOR(code) ((((SANE_Word)(code)) >> 24) & 0xff)
#define SANE_VERSION_MINOR(code) ((((SANE_Word)(code)) >> 16) & 0xff)
#define SANE_VERSION_BUILD(code) ((((SANE_Word)(code)) >>  0) & 0xffff)

#define SANE_NAME_SCAN_RESOLUTION "resolution"
#define SANE_NAME_SCAN_MODE       "mode"
#define SANE_NAME_SCAN_SOURCE     "source"
#define SANE_NAME_SCAN_TL_X      "tl-x"
#define SANE_NAME_SCAN_TL_Y      "tl-y"
#define SANE_NAME_SCAN_BR_X      "br-x"
#define SANE_NAME_SCAN_BR_Y      "br-y"
#define SANE_NAME_PAGE_WIDTH     "page-width"
#define SANE_NAME_PAGE_HEIGHT    "page-height"

//Runtime SANE function pointers (null until loadSaneLibrary() resolves them)
//These shadow the original sane_*() symbol names so existing call sites work unchanged
static SANE_Status (*sane_init)(SANE_Int *, SANE_Auth_Callback) = nullptr;
static void (*sane_exit)(void) = nullptr;
static SANE_Status (*sane_get_devices)(const SANE_Device ***, SANE_Bool) = nullptr;
static SANE_Status (*sane_open)(SANE_String_Const, SANE_Handle *) = nullptr;
static void (*sane_close)(SANE_Handle) = nullptr;
static const SANE_Option_Descriptor *(*sane_get_option_descriptor)(SANE_Handle, SANE_Int) = nullptr;
static SANE_Status (*sane_control_option)(SANE_Handle, SANE_Int, SANE_Action, void *, SANE_Int *) = nullptr;
static SANE_Status (*sane_get_parameters)(SANE_Handle, SANE_Parameters *) = nullptr;
static SANE_Status (*sane_start)(SANE_Handle) = nullptr;
static SANE_Status (*sane_read)(SANE_Handle, SANE_Byte *, SANE_Int, SANE_Int *) = nullptr;
static void (*sane_cancel)(SANE_Handle) = nullptr;
static SANE_String_Const (*sane_strstatus)(SANE_Status) = nullptr;
static SANE_Status (*sane_get_select_fd)(SANE_Handle, SANE_Int *) = nullptr;

static void *g_sane_lib_handle = nullptr;
static bool g_sane_lib_load_attempted = false;
static bool g_sane_lib_available = false;

static bool g_sane_initialized = false;
static int g_sane_ref_count = 0;

static bool g_sane_ld_library_path_sanitized = false;
static QByteArray g_sane_saved_ld_library_path;

static bool g_sane_debug_env_applied = false;
static QByteArray g_sane_saved_sane_debug_dll;

static QByteArray
appImageDir()
{
    QByteArray dir = qgetenv("APPDIR");
    if (dir.isEmpty())
        dir = qgetenv("QSCAN_APPDIR");
    return dir;
}

static QByteArray
joinListForLog(const QList<QByteArray> &parts)
{
    QByteArray out;
    for (int i = 0; i < parts.size(); ++i)
    {
        if (i > 0)
            out += " | ";
        out += parts[i];
    }
    return out;
}

static bool
sanitizeLdLibraryPathForSane(const QByteArray &ld_library_path,
                            QByteArray &sanitized_out,
                            QList<QByteArray> &removed_out,
                            bool &appdir_available_out)
{
    //Workaround for AppImage lib-conflict class
    //When running from an AppImage, LD_LIBRARY_PATH includes AppImage lib dirs.
    //Host SANE backends (e.g. hpaio) are loaded by libsane via dlopen and may
    //transitively pull in host OpenSSL/JPEG/TIFF — which then clash with the
    //AppImage-bundled versions visible through LD_LIBRARY_PATH.
    //This strips AppImage paths before SANE init to let host backends find their
    //matching host libs. A helper process would eliminate this workaround entirely
    //by running SANE in a separate process with a clean loader environment.
    sanitized_out = ld_library_path;
    removed_out.clear();

    if (ld_library_path.isEmpty())
    {
        //Nothing to do
        appdir_available_out = true;
        return false;
    }

    //When running from AppImage, prefer host libs/backends
    //keep user/host LD_LIBRARY_PATH entries that backends may rely on
    QByteArray appdir = appImageDir();
    if (appdir.isEmpty())
    {
        appdir_available_out = false;
        return false;
    }
    appdir_available_out = true;

    const QByteArray prefix1 = appdir + "/usr/lib";
    const QByteArray prefix2 = appdir + "/usr/lib64";

    const QList<QByteArray> parts = ld_library_path.split(':');
    QList<QByteArray> kept;
    kept.reserve(parts.size());

    for (const QByteArray &p : parts)
    {
        if (p.isEmpty())
            continue;

        if (p == prefix1 || p == prefix2 || p.startsWith(prefix1 + "/") || p.startsWith(prefix2 + "/"))
        {
            removed_out.append(p);
            continue;
        }

        kept.append(p);
    }

    sanitized_out = kept.join(":");
    return sanitized_out != ld_library_path;
}

static bool
shouldSanitizeLdLibraryPathForSane()
{
    const QByteArray enabled = qgetenv("QSCAN_SANE_SANITIZE_LD_LIBRARY_PATH");
    return enabled == "1" || enabled == "true" || enabled == "TRUE";
}

static void
maybeApplySaneDebugEnv()
{
    if (g_sane_debug_env_applied)
        return;

    const QByteArray qscan_debug_dll = qgetenv("QSCAN_SANE_DEBUG_DLL");
    if (qscan_debug_dll.isEmpty())
        return;

    g_sane_saved_sane_debug_dll = qgetenv("SANE_DEBUG_DLL");
    qputenv("SANE_DEBUG_DLL", qscan_debug_dll);
    g_sane_debug_env_applied = true;

    Debug(QS("SANE: forwarding debug: SANE_DEBUG_DLL=<%s> (from QSCAN_SANE_DEBUG_DLL)", qscan_debug_dll.constData()));
}

static void
maybeRestoreSaneDebugEnv()
{
    if (!g_sane_debug_env_applied)
        return;

    if (g_sane_ref_count != 0)
        return;

    if (g_sane_saved_sane_debug_dll.isEmpty())
        qunsetenv("SANE_DEBUG_DLL");
    else
        qputenv("SANE_DEBUG_DLL", g_sane_saved_sane_debug_dll);

    g_sane_saved_sane_debug_dll.clear();
    g_sane_debug_env_applied = false;
    Debug(QS("SANE: restored SANE_DEBUG_DLL"));
}

static void
logLoadedSaneLibraryForDebug()
{
    if (!g_sane_lib_available || !sane_init)
    {
        Debug(QS("SANE: library not loaded; cannot determine libsane path"));
        return;
    }

    Dl_info info;
    memset(&info, 0, sizeof(info));
    //sane_init is a function pointer resolved via dlopen; pass the target address
    if (dladdr(reinterpret_cast<void *>(sane_init), &info) == 0)
    {
        Debug(QS("SANE: dladdr(sane_init) failed; cannot determine libsane path"));
        return;
    }

    const char *path = info.dli_fname ? info.dli_fname : "";
    Debug(QS("SANE: libsane loaded from <%s>", path));
}

static void
enterSaneEnvIfNeeded()
{
    if (!shouldSanitizeLdLibraryPathForSane())
        return;

    if (g_sane_ld_library_path_sanitized)
        return;

    maybeApplySaneDebugEnv();

    g_sane_saved_ld_library_path = qgetenv("LD_LIBRARY_PATH");
    Debug(QS("SANE: LD_LIBRARY_PATH before=<%s>", g_sane_saved_ld_library_path.constData()));

    QByteArray sanitized;
    QList<QByteArray> removed;
    bool appdir_available = false;
    const bool changed = sanitizeLdLibraryPathForSane(g_sane_saved_ld_library_path, sanitized, removed, appdir_available);

    //If APPDIR unavailable, keep LD_LIBRARY_PATH unchanged
    //avoids breaking host backends that rely on it
    if (!appdir_available)
    {
        Debug(QS("SANE: LD_LIBRARY_PATH sanitization enabled but APPDIR not available; leaving LD_LIBRARY_PATH unchanged"));
        Debug(QS("SANE: LD_LIBRARY_PATH after=<%s>", g_sane_saved_ld_library_path.constData()));
    }
    else if (!changed)
    {
        Debug(QS("SANE: LD_LIBRARY_PATH sanitization: no AppImage paths found; unchanged"));
        Debug(QS("SANE: LD_LIBRARY_PATH after=<%s>", g_sane_saved_ld_library_path.constData()));
    }
    else
    {
        Debug(QS("SANE: LD_LIBRARY_PATH removed %d entr%s: <%s>",
                 (int)removed.size(), removed.size() == 1 ? "y" : "ies", joinListForLog(removed).constData()));

        if (sanitized.isEmpty())
        {
            qunsetenv("LD_LIBRARY_PATH");
            Debug(QS("SANE: LD_LIBRARY_PATH after=<UNSET>"));
            Debug(QS("SANE: sanitized LD_LIBRARY_PATH (removed AppImage paths; now unset)"));
        }
        else
        {
            qputenv("LD_LIBRARY_PATH", sanitized);
            Debug(QS("SANE: LD_LIBRARY_PATH after=<%s>", sanitized.constData()));
            Debug(QS("SANE: sanitized LD_LIBRARY_PATH (removed AppImage paths)"));
        }
    }
    g_sane_ld_library_path_sanitized = true;
}

static void
leaveSaneEnvIfNeeded()
{
    if (!shouldSanitizeLdLibraryPathForSane())
        return;

    if (!g_sane_ld_library_path_sanitized)
        return;

    if (g_sane_ref_count != 0)
        return;

    if (g_sane_saved_ld_library_path.isEmpty())
        qunsetenv("LD_LIBRARY_PATH");
    else
        qputenv("LD_LIBRARY_PATH", g_sane_saved_ld_library_path);
    g_sane_saved_ld_library_path.clear();
    g_sane_ld_library_path_sanitized = false;
    Debug(QS("SANE: restored LD_LIBRARY_PATH"));

    maybeRestoreSaneDebugEnv();
}

template<typename T>
static bool
resolveSaneSym(T &ptr, const char *name)
{
    ptr = reinterpret_cast<T>(dlsym(g_sane_lib_handle, name));
    return ptr != nullptr;
}

//Load libsane.so.1 at runtime via dlopen
//Called once on first SANE access; if absent, SANE is disabled gracefully
static bool
loadSaneLibrary()
{
    if (g_sane_lib_load_attempted)
        return g_sane_lib_available;

    g_sane_lib_load_attempted = true;

    dlerror();
    g_sane_lib_handle = dlopen("libsane.so.1", RTLD_NOW);
    if (!g_sane_lib_handle)
    {
        Debug(QS("SANE: dlopen(libsane.so.1) failed: %s \u2014 SANE backend disabled", dlerror()));
        return false;
    }

    bool ok = true;
    ok = ok && resolveSaneSym(sane_init, "sane_init");
    ok = ok && resolveSaneSym(sane_exit, "sane_exit");
    ok = ok && resolveSaneSym(sane_get_devices, "sane_get_devices");
    ok = ok && resolveSaneSym(sane_open, "sane_open");
    ok = ok && resolveSaneSym(sane_close, "sane_close");
    ok = ok && resolveSaneSym(sane_get_option_descriptor, "sane_get_option_descriptor");
    ok = ok && resolveSaneSym(sane_control_option, "sane_control_option");
    ok = ok && resolveSaneSym(sane_get_parameters, "sane_get_parameters");
    ok = ok && resolveSaneSym(sane_start, "sane_start");
    ok = ok && resolveSaneSym(sane_read, "sane_read");
    ok = ok && resolveSaneSym(sane_cancel, "sane_cancel");
    ok = ok && resolveSaneSym(sane_strstatus, "sane_strstatus");
    //sane_get_select_fd is optional in some SANE builds
    resolveSaneSym(sane_get_select_fd, "sane_get_select_fd");

    if (!ok)
    {
        Debug(QS("SANE: failed to resolve required symbols \u2014 SANE backend disabled"));
        dlclose(g_sane_lib_handle);
        g_sane_lib_handle = nullptr;
        sane_init = nullptr;
        sane_exit = nullptr;
        sane_get_devices = nullptr;
        sane_open = nullptr;
        sane_close = nullptr;
        sane_get_option_descriptor = nullptr;
        sane_control_option = nullptr;
        sane_get_parameters = nullptr;
        sane_start = nullptr;
        sane_read = nullptr;
        sane_cancel = nullptr;
        sane_strstatus = nullptr;
        sane_get_select_fd = nullptr;
        return false;
    }

    g_sane_lib_available = true;
    Debug(QS("SANE: libsane.so.1 loaded successfully"));
    return true;
}

static bool
ensureSaneInitialized()
{
    if (g_sane_initialized)
        return true;

    //Load libsane.so.1 on first use via dlopen
    if (!loadSaneLibrary())
        return false;

    //Apply debug env just before sane_init() too
    //covers code paths that don't pass through enterSaneEnvIfNeeded()
    maybeApplySaneDebugEnv();

    logLoadedSaneLibraryForDebug();

    SANE_Int version = 0;
    SANE_Status status = sane_init(&version, 0);
    if (status != SANE_STATUS_GOOD)
    {
        Debug(QS("sane_init() FAILED: %d (%s)", status, sane_strstatus(status)));
        return false;
    }

    Debug(QS("SANE initialized, version: %d.%d.%d",
             SANE_VERSION_MAJOR(version), SANE_VERSION_MINOR(version), SANE_VERSION_BUILD(version)));
    g_sane_initialized = true;
    return true;
}

static void
logSaneHostSetupForDebug()
{
    const QByteArray sane_config_dir_env = qgetenv("SANE_CONFIG_DIR");
    const QString sane_config_dir = sane_config_dir_env.isEmpty() ? QStringLiteral("/etc/sane.d") : QString::fromLocal8Bit(sane_config_dir_env);

    Debug(QS("SANE host setup: SANE_CONFIG_DIR=%s", sane_config_dir_env.isEmpty() ? "<UNSET>" : sane_config_dir_env.constData()));

    const QString dll_conf = QDir(sane_config_dir).filePath(QStringLiteral("dll.conf"));
    Debug(QS("SANE host setup: dll.conf exists=%d path=<%s>", QFileInfo::exists(dll_conf) ? 1 : 0, CSTR(dll_conf)));

    const QStringList backend_dirs =
    {
        QStringLiteral("/usr/lib/sane"),
        QStringLiteral("/usr/lib64/sane"),
        QStringLiteral("/usr/local/lib/sane"),
        QStringLiteral("/usr/local/lib64/sane"),
    };

    for (const QString &dir_path : backend_dirs)
    {
        const QDir d(dir_path);
        if (!d.exists())
        {
            Debug(QS("SANE host setup: backend dir missing: <%s>", CSTR(dir_path)));
            continue;
        }

        const QStringList entries = d.entryList(QStringList() << QStringLiteral("libsane-*.so") << QStringLiteral("libsane-*.so.*"), QDir::Files);
        Debug(QS("SANE host setup: backend dir ok: <%s> modules=%d", CSTR(dir_path), (int)entries.size()));
    }

    const QByteArray dlopen_test = qgetenv("QSCAN_SANE_TEST_DLOPEN_BACKENDS");
    if (dlopen_test.isEmpty())
        return;

    const QList<QByteArray> backends = dlopen_test.split(',');
    Debug(QS("SANE host setup: dlopen test requested for %d backend(s)", (int)backends.size()));

    for (QByteArray backend : backends)
    {
        backend = backend.trimmed();
        if (backend.isEmpty())
            continue;

        const QString backend_name = QString::fromLocal8Bit(backend);
        QString found;
        for (const QString &dir_path : backend_dirs)
        {
            const QDir d(dir_path);
            if (!d.exists())
                continue;

            const QStringList matches = d.entryList(QStringList() << QStringLiteral("libsane-") + backend_name + QStringLiteral(".so*")
                                                                  << QStringLiteral("libsane-") + backend_name + QStringLiteral(".so.*"),
                                                    QDir::Files);
            if (!matches.isEmpty())
            {
                found = d.filePath(matches[0]);
                break;
            }
        }

        if (found.isEmpty())
        {
            Debug(QS("SANE host setup: dlopen test: backend <%s>: module not found in standard dirs", backend.constData()));
            continue;
        }

        Debug(QS("SANE host setup: dlopen test: backend <%s>: trying <%s>", backend.constData(), CSTR(found)));

        dlerror();
        void *h = dlopen(found.toLocal8Bit().constData(), RTLD_NOW | RTLD_LOCAL);
        if (!h)
        {
            const char *err = dlerror();
            Debug(QS("SANE host setup: dlopen test: backend <%s>: FAILED: %s", backend.constData(), err ? err : "<unknown>"));
            continue;
        }

        Debug(QS("SANE host setup: dlopen test: backend <%s>: OK", backend.constData()));
        dlclose(h);
    }
}

static void
maybeSaneExit()
{
    if (g_sane_ref_count == 0 && g_sane_initialized)
    {
        Debug(QS("Last SANE backend destroyed, calling sane_exit()"));
        sane_exit();
        g_sane_initialized = false;
    }

    //Even without LD_LIBRARY_PATH sanitization, debug env may be forwarded
    //restore env when SANE is no longer in use
    maybeRestoreSaneDebugEnv();
}

static bool
stringListContains(const SANE_String_Const *list, const char *needle)
{
    if (!list || !needle)
        return false;

    for (int i = 0; list[i] != 0; ++i)
    {
        if (strcmp(list[i], needle) == 0)
            return true;
    }
    return false;
}

static bool
convertLengthMmToSaneUnit(const SANE_Option_Descriptor *opt_desc, double value_mm, double *value_out)
{
    if (!opt_desc || !value_out)
        return false;

    //Treat "NONE" as mm for backends that omit unit metadata
    if (opt_desc->unit == SANE_UNIT_NONE || opt_desc->unit == SANE_UNIT_MM)
    {
        *value_out = value_mm;
        return true;
    }

    //Not all SANE versions expose every unit enum
#if defined(SANE_UNIT_CM)
    if (opt_desc->unit == SANE_UNIT_CM)
    {
        *value_out = value_mm / 10.0;
        return true;
    }
#endif

    //Some backends expose geometry in inches
    //convert if the unit constant exists
#if defined(SANE_UNIT_INCH)
    if (opt_desc->unit == SANE_UNIT_INCH)
    {
        *value_out = value_mm / 25.4; //25.4 mm per inch
        return true;
    }
#endif

    return false;
}

class SaneScannerBackend : public ScannerBackend
{
public:

    SaneScannerBackend() :
        m_handle(nullptr),
        m_current_document_size(),
        m_initialized(false),
        m_open_status(DeviceOpenStatus::Failed),
        m_cancel_requested(false),
        m_read_inactivity_timeout_ms(readReadInactivityTimeoutMsFromEnv()),
        m_duplex_option_index(-1)
    {
        g_sane_ref_count++;
        if (g_sane_ref_count == 1)
            enterSaneEnvIfNeeded();

        Debug(QS("SANE: read inactivity timeout=%lld ms (env: QSCAN_SANE_READ_INACTIVITY_TIMEOUT_MS)",
                 (long long)m_read_inactivity_timeout_ms));
    }

    ~SaneScannerBackend() override
    {
        if (m_handle)
        {
            sane_close(m_handle);
            m_handle = nullptr;
        }

        g_sane_ref_count--;
        if (g_sane_ref_count < 0)
            g_sane_ref_count = 0;
        maybeSaneExit();
        leaveSaneEnvIfNeeded();
    }

    bool
    initialize(const QString &device_name) override
    {
        if (m_initialized && m_handle)
            return true;

        if (!ensureSaneInitialized())
        {
            m_open_status = DeviceOpenStatus::Failed;
            return false;
        }

        Debug(QS("Opening SANE device <%s>", CSTR(device_name)));
        SANE_Status status = sane_open(device_name.toLocal8Bit().constData(), &m_handle);
        if (status != SANE_STATUS_GOOD)
        {
            Debug(QS("sane_open() FAILED: %d (%s)", status, sane_strstatus(status)));
            m_open_status = status == SANE_STATUS_DEVICE_BUSY ? DeviceOpenStatus::DeviceBusy
                                                             : DeviceOpenStatus::Failed;
            m_handle = nullptr;
            return false;
        }

        queryCapabilities();
        m_initialized = true;
        m_open_status = DeviceOpenStatus::Opened;
        return true;
    }

    //Classification of last initialize() attempt, kept across retries
    DeviceOpenStatus
    openStatus() const override
    {
        return m_open_status;
    }

    void
    cancelScan() override
    {
        if (m_handle)
            sane_cancel(m_handle);
        m_cancel_requested.store(true);
    }

    bool
    isOpen() const override
    {
        return m_handle != nullptr;
    }

    ScanCapabilities
    capabilities() const override
    {
        return m_capabilities;
    }

    QSizeF
    currentDocumentSize() const override
    {
        return m_current_document_size;
    }

    bool
    documentSizeIsReported() const override
    {
        return false;
    }

    bool
    scan(const ScanParameters &params, const PageCallback &on_page, QString &error_out) override
    {
        //Validate backend state
        if (!m_handle)
        {
            error_out = QStringLiteral("Scanner not initialized");
            return false;
        }

        //Apply scan options before starting the SANE pipeline
        //SANE: options must be set before sane_start()
        m_cancel_requested.store(false);
        applyScanParameters(params);
        applyScanArea(params);

        //Multi-page loop: sane_start->readImage->EOF, stop on NO_DOCS or cancel
        //Canonical SANE flow for multi-page ADF is:
        //sane_start() -> sane_read() until EOF -> sane_start() for next page
        int page_number = 0;
        while (true)
        {
            if (m_cancel_requested.load())
                return true;

            //Start next page; retry while scanner finishes returning to home
            QElapsedTimer page_timer;
            page_timer.start();
            QElapsedTimer busy_timer;
            SANE_Status status = sane_start(m_handle);
            while (status == SANE_STATUS_DEVICE_BUSY)
            {
                if (!busy_timer.isValid())
                {
                    Debug(QS("SANE sane_start: device busy; waiting for scanner"));
                    busy_timer.start();
                }
                if (m_cancel_requested.load())
                    return true;
                if (busy_timer.elapsed() >= 15000)
                {
                    error_out = QStringLiteral("Scanner busy for more than 15 seconds");
                    return false;
                }
                QThread::msleep(200);
                status = sane_start(m_handle);
            }
            if (status == SANE_STATUS_GOOD && busy_timer.isValid())
                Debug(QS("SANE sane_start: scanner ready after %lld ms", (long long)busy_timer.elapsed()));
            if (status == SANE_STATUS_NO_DOCS)
            {
                //ADF empty/end of batch
                break;
            }
            if (status != SANE_STATUS_GOOD)
            {
                error_out = QStringLiteral("Failed to start scan: %1").arg(sane_strstatus(status));
                return false;
            }
            const qint64 start_ms = page_timer.elapsed();

            bool cancelled = false;
            ReadTermination read_termination = ReadEndedAtEof;
            QString read_error;

            //Read one page
            ScanImage image = readImage(&cancelled, &read_error, &read_termination);
            Debug(QS("SANE page timing: sane_start=%lld ms read=%lld ms total=%lld ms",
                     (long long)start_ms, (long long)(page_timer.elapsed() - start_ms),
                     (long long)page_timer.elapsed()));

            //Collect effective backend settings for downstream logging/debug
            qscan::ScanPageInfo page_info;
            page_info.backend_kind = QStringLiteral("SANE");
            page_info.backend_details.insert(QStringLiteral("sane.page_number"), page_number);

            if (!image.isNull())
            {
                page_info.backend_details.insert(QStringLiteral("image.width_px"), image.width());
                page_info.backend_details.insert(QStringLiteral("image.height_px"), image.height());
                page_info.backend_details.insert(QStringLiteral("image.bits_per_sample"), image.bitsPerSample());
                page_info.backend_details.insert(QStringLiteral("image.channels"), image.channelCount());
                Debug(QS("SANE page image: %dx%d px bits=%d channels=%d",
                         image.width(), image.height(), image.bitsPerSample(), image.channelCount()));
            }

            if (read_termination == ReadNeedsCancelCleanup || read_termination == ReadEndedWithoutEof)
            {
                //Cancel resets the SANE pipeline so the next sane_start() works
                //ReadEndedWithoutEof means the EOF drain in readImage() also failed,
                //so the backend is stuck in reading state and needs explicit cleanup
                sane_cancel(m_handle);
                if (read_termination == ReadEndedWithoutEof)
                    page_info.backend_details.insert(QStringLiteral("sane.read_termination"), QStringLiteral("expected-bytes-no-eof"));
            }
            else if (read_termination == ReadEndedAtEof)
            {
                int dpi = 0;
                if (getOptionInt(SANE_NAME_SCAN_RESOLUTION, dpi))
                {
                    page_info.has_effective_resolution_dpi = true;
                    page_info.effective_resolution_dpi = dpi;
                }

                QString mode;
                if (getOptionString(SANE_NAME_SCAN_MODE, mode))
                {
                    page_info.has_effective_color_mode = true;
                    page_info.effective_color_mode = mode;
                    page_info.backend_details.insert(QStringLiteral("sane.mode"), mode);
                    Debug(QS("SANE page: requested resolution=%d mode=<%s>; effective resolution=%d mode=<%s>",
                             params.resolution, CSTR(params.color_mode), dpi, CSTR(mode)));
                }

                QString src;
                if (getOptionString(SANE_NAME_SCAN_SOURCE, src))
                    page_info.backend_details.insert(QStringLiteral("sane.source"), src);

                SANE_Parameters parms;
                if (sane_get_parameters(m_handle, &parms) == SANE_STATUS_GOOD)
                {
                    page_info.backend_details.insert(QStringLiteral("sane.format"), (int)parms.format);
                    page_info.backend_details.insert(QStringLiteral("sane.depth"), (int)parms.depth);
                    page_info.backend_details.insert(QStringLiteral("sane.pixels_per_line"), (int)parms.pixels_per_line);
                    page_info.backend_details.insert(QStringLiteral("sane.lines"), (int)parms.lines);
                    page_info.backend_details.insert(QStringLiteral("sane.bytes_per_line"), (int)parms.bytes_per_line);
                }
            }

            if (cancelled || m_cancel_requested.load())
                return true;

            if (image.isNull())
            {
                error_out = read_error.isEmpty() ? QStringLiteral("Failed to read image data") : read_error;
                return false;
            }

            //Blank page detection for ADF/duplex
            if (params.skip_blank_pages && isBlankPage(PageRenderer::displayImage(image), params.blank_threshold_percent))
            {
                Debug(QS("Skipping blank page %d", page_number));
                page_number++;
                continue;
            }

            if (!on_page(image, page_info))
                return true;

            page_number++;

            if (!params.use_adf)
            {
                //Flatbed: one page per request; cancel resets the backend so
                //area/mode changes before the next scan take effect
                sane_cancel(m_handle);
                break;
            }
        }

        return true;
    }

private:
    enum ReadTermination
    {
        ReadEndedAtEof,
        ReadEndedWithoutEof,
        ReadNeedsCancelCleanup
    };

    static qint64
    readReadInactivityTimeoutMsFromEnv()
    {
        //Expose scan stream watchdog as an environment override
        //keeps GUI/backend interface stable while allowing tuning for broken drivers
        static const qint64 default_ms = 30LL * 1000LL;

        const QByteArray raw = qgetenv("QSCAN_SANE_READ_INACTIVITY_TIMEOUT_MS");
        if (raw.isEmpty())
            return default_ms;

        bool ok = false;
        const qlonglong v = QString::fromLocal8Bit(raw).trimmed().toLongLong(&ok);
        if (!ok)
            return default_ms;

        //Allow disabling via <=0 for debugging
        return (qint64)v;
    }

    //SANE state handle,owned by backend
    SANE_Handle m_handle;
    ScanCapabilities m_capabilities;
    QSizeF m_current_document_size;
    bool m_initialized;
    DeviceOpenStatus m_open_status;
    std::atomic<bool> m_cancel_requested;
    qint64 m_read_inactivity_timeout_ms;

    //Cached translation helpers for SANE stringly-typed options
    QStringList m_sane_source_strings;
    QString m_sane_source_flatbed;
    QString m_sane_source_adf_simplex;
    QString m_sane_source_adf_duplex;

    int m_duplex_option_index;
    QString m_duplex_value_on;
    QString m_duplex_value_off;

    static bool
    isAnyTokenContained(const QString &haystack_lower, const QStringList &tokens_lower)
    {
        foreach (const QString &tok, tokens_lower)
        {
            if (haystack_lower.contains(tok))
                return true;
        }
        return false;
    }

    static bool
    isPreferredExact(const QString &value, const QStringList &preferred)
    {
        foreach (const QString &p, preferred)
        {
            if (value.compare(p, Qt::CaseInsensitive) == 0)
                return true;
        }
        return false;
    }

    static void
    upgradeToPreferredExact(QString &current, const QString &candidate, const QStringList &preferred_exact)
    {
        if (candidate.isEmpty())
            return;

        if (current.isEmpty())
        {
            current = candidate;
            return;
        }

        //Prefer canonical names if available
        bool curr_pref = isPreferredExact(current, preferred_exact);
        bool cand_pref = isPreferredExact(candidate, preferred_exact);
        if (cand_pref && !curr_pref)
            current = candidate;
    }

    QString
    selectSaneSourceString(bool use_adf, bool use_duplex) const
    {
        if (!use_adf)
        {
            if (!m_sane_source_flatbed.isEmpty())
                return m_sane_source_flatbed;

            //Fallback: try any flatbed/platen-ish source
            foreach (const QString &s, m_sane_source_strings)
            {
                QString l = s.toLower();
                if (l.contains("flatbed") || l.contains("platen"))
                    return s;
            }
            return QString();
        }

        if (use_duplex && !m_sane_source_adf_duplex.isEmpty())
            return m_sane_source_adf_duplex;

        if (!m_sane_source_adf_simplex.isEmpty())
            return m_sane_source_adf_simplex;

        //Fallback: any ADF/feeder-ish source
        foreach (const QString &s, m_sane_source_strings)
        {
            QString l = s.toLower();
            if (l.contains("adf") || l.contains("feeder") || l.contains("automatic document feeder") || l.contains("document feeder"))
                return s;
        }

        return QString();
    }

    int
    findOptionIndexByName(const char *option_name) const
    {
        if (!m_handle || !option_name)
            return -1;

        //SANE option 0 is meta (option-count), start at 1 and keep scan bounded
        for (int i = 1; i < 100; ++i)
        {
            const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, i);
            if (!opt_desc)
                break;

            if (!opt_desc->name)
                continue;

            if (strcmp(opt_desc->name, option_name) == 0)
                return i;
        }
        return -1;
    }

    bool
    getOptionInt(const char *option_name, int &value_out) const
    {
        if (!m_handle)
            return false;

        const int index = findOptionIndexByName(option_name);
        if (index < 0)
            return false;

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        if (!opt_desc)
            return false;

        if (opt_desc->type == SANE_TYPE_INT)
        {
            SANE_Int v = 0;
            if (sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, &v, 0) != SANE_STATUS_GOOD)
                return false;
            value_out = (int)v;
            return true;
        }

        if (opt_desc->type == SANE_TYPE_FIXED)
        {
            SANE_Fixed v = 0;
            if (sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, &v, 0) != SANE_STATUS_GOOD)
                return false;
            value_out = (int)SANE_UNFIX(v);
            return true;
        }

        return false;
    }

    bool
    getOptionString(const char *option_name, QString &value_out) const
    {
        value_out.clear();

        if (!m_handle)
            return false;

        const int index = findOptionIndexByName(option_name);
        if (index < 0)
            return false;

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        if (!opt_desc)
            return false;

        if (opt_desc->type != SANE_TYPE_STRING || opt_desc->size <= 0)
            return false;

        QByteArray buf;
        buf.resize(opt_desc->size + 1);
        memset(buf.data(), 0, (size_t)buf.size());

        if (sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, buf.data(), 0) != SANE_STATUS_GOOD)
            return false;

        value_out = QString::fromLocal8Bit(buf.constData()).trimmed();
        return !value_out.isEmpty();
    }

    //optionIsInactive(name) -> bool
    //True when the option is absent or marked inactive by the backend
    bool
    optionIsInactive(const char *option_name) const
    {
        const int index = findOptionIndexByName(option_name);
        if (index < 0)
            return true;

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        return !opt_desc || (opt_desc->cap & SANE_CAP_INACTIVE);
    }

    //readLengthMm(name, mm) -> bool
    //GET a FIXED/INT length option as mm; false when absent, inactive or not a length
    bool
    readLengthMm(const char *option_name, double &mm_out) const
    {
        mm_out = 0.0;
        if (!m_handle)
            return false;

        const int index = findOptionIndexByName(option_name);
        if (index < 0)
            return false;

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        if (!opt_desc || (opt_desc->cap & SANE_CAP_INACTIVE))
            return false;

        double raw = 0.0;
        if (opt_desc->type == SANE_TYPE_FIXED)
        {
            SANE_Fixed v = 0;
            if (sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, &v, 0) != SANE_STATUS_GOOD)
                return false;
            raw = SANE_UNFIX(v);
        }
        else if (opt_desc->type == SANE_TYPE_INT)
        {
            SANE_Int v = 0;
            if (sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, &v, 0) != SANE_STATUS_GOOD)
                return false;
            raw = (double)v;
        }
        else
        {
            return false;
        }

        if (opt_desc->unit != SANE_UNIT_NONE && opt_desc->unit != SANE_UNIT_MM)
            return false;

        mm_out = raw;
        return true;
    }

    //logOptionDescriptor(name) -> void
    //Logs one SANE option: type, unit, capability flags, range or list, current value
    void
    logOptionDescriptor(const char *option_name) const
    {
        if (!m_handle || !option_name)
            return;

        const int index = findOptionIndexByName(option_name);
        if (index < 0)
        {
            Debug(QS("SANE option <%s>: absent", option_name));
            return;
        }

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        if (!opt_desc)
            return;

        const char *type_name = "?";
        switch (opt_desc->type)
        {
            case SANE_TYPE_BOOL: type_name = "bool"; break;
            case SANE_TYPE_INT: type_name = "int"; break;
            case SANE_TYPE_FIXED: type_name = "fixed"; break;
            case SANE_TYPE_STRING: type_name = "string"; break;
            case SANE_TYPE_BUTTON: type_name = "button"; break;
            case SANE_TYPE_GROUP: type_name = "group"; break;
        }

        const char *unit_name = "?";
        switch (opt_desc->unit)
        {
            case SANE_UNIT_NONE: unit_name = "none"; break;
            case SANE_UNIT_PIXEL: unit_name = "pixel"; break;
            case SANE_UNIT_BIT: unit_name = "bit"; break;
            case SANE_UNIT_MM: unit_name = "mm"; break;
            case SANE_UNIT_DPI: unit_name = "dpi"; break;
            case SANE_UNIT_PERCENT: unit_name = "percent"; break;
            case SANE_UNIT_MICROSECOND: unit_name = "us"; break;
        }

        QString extra;
        if (opt_desc->constraint_type == SANE_CONSTRAINT_RANGE && opt_desc->constraint.range)
        {
            const bool fixed = opt_desc->type == SANE_TYPE_FIXED;
            const double min = fixed ? SANE_UNFIX(opt_desc->constraint.range->min)
                                     : (double)opt_desc->constraint.range->min;
            const double max = fixed ? SANE_UNFIX(opt_desc->constraint.range->max)
                                     : (double)opt_desc->constraint.range->max;
            extra = QStringLiteral("range=%1..%2")
                        .arg(min, 0, 'g', 6).arg(max, 0, 'g', 6);
        }
        else if (opt_desc->constraint_type == SANE_CONSTRAINT_STRING_LIST
                 && opt_desc->constraint.string_list)
        {
            QStringList values;
            for (int j = 0; opt_desc->constraint.string_list[j] && j < 32; ++j)
                values << QString::fromLocal8Bit(opt_desc->constraint.string_list[j]);
            extra = QStringLiteral("values=<%1>").arg(values.join(QLatin1Char('|')));
        }

        QString current;
        if (opt_desc->type != SANE_TYPE_GROUP && opt_desc->type != SANE_TYPE_BUTTON
            && !(opt_desc->cap & SANE_CAP_INACTIVE))
        {
            if (opt_desc->type == SANE_TYPE_BOOL)
            {
                SANE_Bool v = 0;
                if (sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, &v, 0) == SANE_STATUS_GOOD)
                    current = QStringLiteral(" value=%1").arg((int)v);
            }
            else if (opt_desc->type == SANE_TYPE_INT)
            {
                SANE_Int v = 0;
                if (sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, &v, 0) == SANE_STATUS_GOOD)
                    current = QStringLiteral(" value=%1").arg((int)v);
            }
            else if (opt_desc->type == SANE_TYPE_FIXED)
            {
                SANE_Fixed v = 0;
                if (sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, &v, 0) == SANE_STATUS_GOOD)
                    current = QStringLiteral(" value=%1").arg(SANE_UNFIX(v), 0, 'g', 6);
            }
            else if (opt_desc->type == SANE_TYPE_STRING && opt_desc->size > 0)
            {
                QByteArray buf(opt_desc->size + 1, '\0');
                if (sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, buf.data(), 0) == SANE_STATUS_GOOD)
                    current = QStringLiteral(" value=<%1>")
                                  .arg(QString::fromLocal8Bit(buf.constData()).trimmed());
            }
        }

        Debug(QS("SANE option <%s>: type=%s unit=%s cap=%s%s %s%s",
                 option_name, type_name, unit_name,
                 (opt_desc->cap & SANE_CAP_SOFT_SELECT) ? "soft" : "ro",
                 (opt_desc->cap & SANE_CAP_INACTIVE) ? ",inactive" : "",
                 CSTR(extra), CSTR(current)));
    }

    bool
    setOptionValueMm(const char *option_name, double value_mm)
    {
        int index = findOptionIndexByName(option_name);
        if (index < 0)
            return false;

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        if (!opt_desc)
            return false;

        if ((opt_desc->cap & SANE_CAP_SOFT_SELECT) == 0)
            return false;

        double value = 0.0;
        if (!convertLengthMmToSaneUnit(opt_desc, value_mm, &value))
            return false;

        if (opt_desc->type == SANE_TYPE_FIXED)
        {
            SANE_Fixed v = SANE_FIX(value);
            SANE_Status st = sane_control_option(m_handle, index, SANE_ACTION_SET_VALUE, &v, 0);
            if (st != SANE_STATUS_GOOD)
                Debug(QS("SANE set <%s> FAILED: %s", option_name, sane_strstatus(st)));
            return st == SANE_STATUS_GOOD;
        }
        if (opt_desc->type == SANE_TYPE_INT)
        {
            SANE_Int v = (SANE_Int)value;
            SANE_Status st = sane_control_option(m_handle, index, SANE_ACTION_SET_VALUE, &v, 0);
            if (st != SANE_STATUS_GOOD)
                Debug(QS("SANE set <%s> FAILED: %s", option_name, sane_strstatus(st)));
            return st == SANE_STATUS_GOOD;
        }
        return false;
    }

    //setOptionString(name, value) -> set
    //Writes an advertised string-list option, case-insensitive match
    bool
    setOptionString(const char *option_name, const QString &value)
    {
        int index = findOptionIndexByName(option_name);
        if (index < 0)
            return false;

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        if (!opt_desc)
            return false;
        if ((opt_desc->cap & SANE_CAP_SOFT_SELECT) == 0)
            return false;
        if (opt_desc->type != SANE_TYPE_STRING)
            return false;
        if (opt_desc->constraint_type != SANE_CONSTRAINT_STRING_LIST || !opt_desc->constraint.string_list)
            return false;

        const char *chosen = nullptr;
        for (int i = 0; opt_desc->constraint.string_list[i]; ++i)
        {
            const QString listed = QString::fromLocal8Bit(opt_desc->constraint.string_list[i]);
            if (listed.compare(value, Qt::CaseInsensitive) == 0)
            {
                chosen = opt_desc->constraint.string_list[i];
                break;
            }
        }
        if (!chosen)
            return false;

        QByteArray raw(chosen);
        const int max_len = (int)opt_desc->size;
        if (max_len <= 1)
            return false;
        if (raw.size() >= max_len)
            raw.truncate(max_len - 1);

        QByteArray buf(max_len, '\0');
        memcpy(buf.data(), raw.constData(), raw.size());
        buf[max_len - 1] = '\0';

        const SANE_Status st = sane_control_option(m_handle, index, SANE_ACTION_SET_VALUE, buf.data(), 0);
        if (st != SANE_STATUS_GOOD)
            Debug(QS("SANE set <%s>=<%s> FAILED: %s", option_name, chosen, sane_strstatus(st)));
        return st == SANE_STATUS_GOOD;
    }

    int
    setOptionInt(const char *option_name, int value)
    {
        const int index = findOptionIndexByName(option_name);
        if (index < 0)
            return -1;

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        if (!opt_desc)
            return -1;
        if ((opt_desc->cap & SANE_CAP_SOFT_SELECT) == 0)
            return -1;
        if (opt_desc->cap & SANE_CAP_INACTIVE)
            return -1;
        if (opt_desc->type != SANE_TYPE_INT)
            return -1;

        //Validate value against advertised range or word list
        if (opt_desc->constraint_type == SANE_CONSTRAINT_RANGE && opt_desc->constraint.range)
        {
            const SANE_Word min = opt_desc->constraint.range->min;
            const SANE_Word max = opt_desc->constraint.range->max;
            const SANE_Word quant = opt_desc->constraint.range->quant;
            if (value < (int)min || value > (int)max
                || (quant > 1 && ((SANE_Word)value - min) % quant != 0))
                return -1;
        }
        else if (opt_desc->constraint_type == SANE_CONSTRAINT_WORD_LIST && opt_desc->constraint.word_list)
        {
            const int count = opt_desc->constraint.word_list[0];
            bool found = false;
            for (int j = 1; j <= count; ++j)
            {
                if ((int)opt_desc->constraint.word_list[j] == value)
                {
                    found = true;
                    break;
                }
            }
            if (!found)
                return -1;
        }

        SANE_Int v = value;
        SANE_Status st = sane_control_option(m_handle, index, SANE_ACTION_SET_VALUE, &v, 0);
        if (st != SANE_STATUS_GOOD)
        {
            Debug(QS("SANE set <%s>=%d FAILED: %s", option_name, value, sane_strstatus(st)));
            return -1;
        }

        //Report backend-accepted value
        SANE_Int applied = 0;
        st = sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, &applied, 0);
        if (st != SANE_STATUS_GOOD)
        {
            Debug(QS("SANE set <%s>=%d FAILED readback: %s", option_name, value, sane_strstatus(st)));
            return -1;
        }
        Debug(QS("SANE set <%s> requested=%d effective=%d", option_name, value, (int)applied));
        return (int)applied;
    }

    //scanAreaIsValid() -> valid
    //True when the backend advertises no validity flag or reports the area valid
    bool
    scanAreaIsValid() const
    {
        int index = findOptionIndexByName("scan-area-is-valid");
        if (index < 0)
            return true;

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        if (!opt_desc || opt_desc->type != SANE_TYPE_BOOL)
            return true;

        SANE_Bool v = SANE_TRUE;
        if (sane_control_option(m_handle, index, SANE_ACTION_GET_VALUE, &v, 0) != SANE_STATUS_GOOD)
            return true;
        return v == SANE_TRUE;
    }

    //namedScanAreaFor(params) -> preset
    //Backend preset name matching the request; empty for a custom area
    QString
    namedScanAreaFor(const ScanParameters &params) const
    {
        if (params.auto_page_size)
            return QStringLiteral("Maximum");

        const QString paper = documentSizePaperNameForMm(params.scan_area);
        if (paper.isEmpty())
            return QString();

        if (paper == QLatin1String("A5"))
        {
            return params.scan_area.width() <= params.scan_area.height()
                ? QStringLiteral("A5 Portrait")
                : QStringLiteral("A5 Landscape");
        }

        return paper;
    }

    //setOptionBool(name, value) -> bool
    //Writes a SANE_TYPE_BOOL option
    bool
    setOptionBool(const char *option_name, bool value)
    {
        int index = findOptionIndexByName(option_name);
        if (index < 0)
            return false;

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        if (!opt_desc || opt_desc->type != SANE_TYPE_BOOL)
            return false;
        if ((opt_desc->cap & SANE_CAP_SOFT_SELECT) == 0)
            return false;

        SANE_Bool v = value ? SANE_TRUE : SANE_FALSE;
        SANE_Status st = sane_control_option(m_handle, index, SANE_ACTION_SET_VALUE, &v, 0);
        if (st != SANE_STATUS_GOOD)
            Debug(QS("SANE set <%s> FAILED: %s", option_name, sane_strstatus(st)));
        return st == SANE_STATUS_GOOD;
    }

    //Set an option to the maximum of its range, in the option's own unit
    bool
    setOptionToMax(const char *option_name)
    {
        int index = findOptionIndexByName(option_name);
        if (index < 0)
            return false;

        const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, index);
        if (!opt_desc)
            return false;
        if ((opt_desc->cap & SANE_CAP_SOFT_SELECT) == 0)
            return false;
        if (opt_desc->constraint_type != SANE_CONSTRAINT_RANGE || !opt_desc->constraint.range)
            return false;

        SANE_Status st = SANE_STATUS_INVAL;
        if (opt_desc->type == SANE_TYPE_FIXED)
        {
            SANE_Fixed v = opt_desc->constraint.range->max;
            st = sane_control_option(m_handle, index, SANE_ACTION_SET_VALUE, &v, 0);
        }
        else if (opt_desc->type == SANE_TYPE_INT)
        {
            SANE_Int v = (SANE_Int)opt_desc->constraint.range->max;
            st = sane_control_option(m_handle, index, SANE_ACTION_SET_VALUE, &v, 0);
        }

        if (st != SANE_STATUS_GOOD)
            Debug(QS("SANE set max <%s> FAILED: %s", option_name, sane_strstatus(st)));
        return st == SANE_STATUS_GOOD;
    }

    void
    queryCapabilities()
    {
        //Initialize conservative capabilities defaults without device-specific probing
        m_capabilities = ScanCapabilities();
        m_capabilities.preview_mode = PreviewMode::SingleImage;
        m_capabilities.supports_scan_settings = true;
        m_capabilities.supports_multi_page = false;
        m_capabilities.supports_auto_feed = false;

        if (!m_handle)
            return;

        //Reset cached mappings
        m_sane_source_strings.clear();
        m_sane_source_flatbed.clear();
        m_sane_source_adf_simplex.clear();
        m_sane_source_adf_duplex.clear();
        m_duplex_option_index = -1;
        m_duplex_value_on.clear();
        m_duplex_value_off.clear();

        bool has_scan_area = false;

        //Probe option descriptors and translate backend enums into app capabilities
        //SANE option 0 is meta
        //SANE: hard cap (100) avoids unbounded probing on broken backends
        for (int i = 1; i < 100; ++i)
        {
            const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, i);
            if (!opt_desc)
                break;

            if (!opt_desc->name)
                continue;

            if (strcmp(opt_desc->name, SANE_NAME_SCAN_RESOLUTION) == 0)
            {
                //Common DPI ladder the UI offers, kept small for continuous
                //ranges and discrete string lists alike
                static const int k_presets[] = {
                    75, 150, 300, 600, 1200, 2400, 3200, 4800, 6400, 9600, 12800
                };
                m_capabilities.supported_resolutions.clear();
                if (opt_desc->type == SANE_TYPE_INT && opt_desc->constraint_type == SANE_CONSTRAINT_RANGE
                    && opt_desc->constraint.range)
                {
                    SANE_Int min_res = opt_desc->constraint.range->min;
                    SANE_Int max_res = opt_desc->constraint.range->max;
                    for (int r : k_presets)
                    {
                        if (min_res <= r && r <= max_res)
                            m_capabilities.supported_resolutions << r;
                    }
                }
                else if (opt_desc->type == SANE_TYPE_INT
                         && opt_desc->constraint_type == SANE_CONSTRAINT_WORD_LIST
                         && opt_desc->constraint.word_list)
                {
                    const int count = opt_desc->constraint.word_list[0];
                    for (int r : k_presets)
                    {
                        for (int j = 1; j <= count; ++j)
                        {
                            if (opt_desc->constraint.word_list[j] == r)
                            {
                                m_capabilities.supported_resolutions << r;
                                break;
                            }
                        }
                    }
                }
                else if (opt_desc->type == SANE_TYPE_STRING
                         && opt_desc->constraint_type == SANE_CONSTRAINT_STRING_LIST
                         && opt_desc->constraint.string_list)
                {
                    for (int r : k_presets)
                    {
                        for (int j = 0; opt_desc->constraint.string_list[j] != 0; ++j)
                        {
                            bool ok = false;
                            const int listed = QString::fromLatin1(opt_desc->constraint.string_list[j]).trimmed().toInt(&ok);
                            if (ok && listed == r)
                            {
                                m_capabilities.supported_resolutions << r;
                                break;
                            }
                        }
                    }
                }
                if (m_capabilities.supported_resolutions.isEmpty())
                {
                    Debug(QS("SANE resolution ERROR: no common DPI preset matches advertised constraint type=%d constraint=%d",
                             (int)opt_desc->type, (int)opt_desc->constraint_type));
                }
            }
            else if (strcmp(opt_desc->name, SANE_NAME_SCAN_MODE) == 0)
            {
                if (opt_desc->type == SANE_TYPE_STRING && opt_desc->constraint_type == SANE_CONSTRAINT_STRING_LIST)
                {
                    m_capabilities.supported_color_modes.clear();
                    for (int j = 0; opt_desc->constraint.string_list[j] != 0; ++j)
                    {
                        const char *mode_str = opt_desc->constraint.string_list[j];
                        if (strcasecmp(mode_str, "Color") == 0)
                            m_capabilities.supported_color_modes << "Color";
                        else if (strcasecmp(mode_str, "Gray") == 0)
                            m_capabilities.supported_color_modes << "Gray";
                        else if (strcasecmp(mode_str, "Lineart") == 0 || strcasecmp(mode_str, "Binary") == 0)
                            m_capabilities.supported_color_modes << "BW";
                    }
                }
            }
            else if (strcmp(opt_desc->name, SANE_NAME_SCAN_SOURCE) == 0)
            {
                if (opt_desc->type == SANE_TYPE_STRING && opt_desc->constraint_type == SANE_CONSTRAINT_STRING_LIST)
                {
                    //Collect reported source names and build internal mappings
                    m_capabilities.supported_input_sources.clear();
                    m_sane_source_strings.clear();

                    for (int j = 0; opt_desc->constraint.string_list[j] != 0; ++j)
                    {
                        const char *src = opt_desc->constraint.string_list[j];
                        QString srcq = QString::fromLatin1(src);
                        m_capabilities.supported_input_sources << srcq;
                        m_sane_source_strings << srcq;

                        QString lower = srcq.toLower();
                        bool is_flatbed = lower.contains("flatbed") || lower.contains("platen");
                        bool is_adf = lower.contains("automatic document feeder") || lower.contains("document feeder") || lower.contains("adf") || lower.contains("feeder");
                        bool is_duplex = lower.contains("duplex");

                        //Bare "Duplex" source (without ADF/feeder qualifier) implies ADF
                        //Duplex scanning requires a document feeder; seen on HP hpaio backends
                        //that expose ["Flatbed", "ADF", "Duplex"] instead of "ADF Duplex"
                        if (is_duplex && !is_adf && !is_flatbed)
                            is_adf = true;

                        if (is_flatbed)
                        {
                            //Prefer canonical names when possible
                            upgradeToPreferredExact(m_sane_source_flatbed, srcq, QStringList() << "Flatbed" << "Platen");
                        }

                        if (is_adf && !is_duplex)
                        {
                            upgradeToPreferredExact(m_sane_source_adf_simplex, srcq,
                                                  QStringList() << "Automatic Document Feeder" << "ADF" << "Feeder");
                        }

                        if (is_adf && is_duplex)
                        {
                            upgradeToPreferredExact(m_sane_source_adf_duplex, srcq,
                                                  QStringList() << "ADF Duplex" << "Duplex" << "Automatic Document Feeder Duplex");
                        }

                        //if any source mentions ADF/Feeder, treat device as having an automatic feeder
                        //Many backends use variants like "ADF Front"/"ADF Back" instead of exact "ADF"
                        if (is_adf)
                        {
                            m_capabilities.supports_auto_feed = true;
                            m_capabilities.supports_multi_page = true;
                        }

                        //detect duplex variants in source names (e.g. "ADF Duplex")
                        if (srcq.toLower().contains("duplex"))
                        {
                            m_capabilities.supports_duplex = true;
                            if (m_capabilities.supported_scan_sides.isEmpty())
                                m_capabilities.supported_scan_sides << "Simplex" << "Duplex";
                        }
                    }
                }
            }
            else if (strcmp(opt_desc->name, "depth") == 0)
            {
                //Depths storable by ScanImage
                static const int k_depths[] = { 8, 16 };
                m_capabilities.supported_depths.clear();
                if (opt_desc->type == SANE_TYPE_INT && opt_desc->constraint_type == SANE_CONSTRAINT_RANGE
                    && opt_desc->constraint.range)
                {
                    const SANE_Word min_depth = opt_desc->constraint.range->min;
                    const SANE_Word max_depth = opt_desc->constraint.range->max;
                    const SANE_Word quant_depth = opt_desc->constraint.range->quant;
                    for (int d : k_depths)
                    {
                        if ((SANE_Word)d >= min_depth && (SANE_Word)d <= max_depth
                            && (quant_depth <= 1 || ((SANE_Word)d - min_depth) % quant_depth == 0))
                            m_capabilities.supported_depths << d;
                    }
                }
                else if (opt_desc->type == SANE_TYPE_INT
                         && opt_desc->constraint_type == SANE_CONSTRAINT_WORD_LIST
                         && opt_desc->constraint.word_list)
                {
                    const int count = opt_desc->constraint.word_list[0];
                    for (int d : k_depths)
                    {
                        for (int j = 1; j <= count; ++j)
                        {
                            if ((int)opt_desc->constraint.word_list[j] == d)
                            {
                                m_capabilities.supported_depths << d;
                                break;
                            }
                        }
                    }
                }
                else if (opt_desc->type == SANE_TYPE_STRING
                         && opt_desc->constraint_type == SANE_CONSTRAINT_STRING_LIST
                         && opt_desc->constraint.string_list)
                {
                    for (int d : k_depths)
                    {
                        for (int j = 0; opt_desc->constraint.string_list[j] != 0; ++j)
                        {
                            bool ok = false;
                            const int listed = QString::fromLatin1(opt_desc->constraint.string_list[j]).trimmed().toInt(&ok);
                            if (ok && listed == d)
                            {
                                m_capabilities.supported_depths << d;
                                break;
                            }
                        }
                    }
                }
            }

            //detect explicit duplex option if present (some backends expose a separate option)
            else if (strstr(opt_desc->name, "duplex") != nullptr || strstr(opt_desc->name, "Duplex") != nullptr)
            {
                m_capabilities.supports_duplex = true;

                //Cache index+values so applyScanParameters can translate clean booleans
                if (m_duplex_option_index < 0)
                    m_duplex_option_index = i;

                if (opt_desc->type == SANE_TYPE_BOOL)
                {
                    if (m_capabilities.supported_scan_sides.isEmpty())
                        m_capabilities.supported_scan_sides << "Simplex" << "Duplex";
                }
                else if (opt_desc->type == SANE_TYPE_STRING && opt_desc->constraint_type == SANE_CONSTRAINT_STRING_LIST)
                {
                    m_capabilities.supported_scan_sides.clear();
                    for (int j = 0; opt_desc->constraint.string_list[j] != 0; ++j)
                    {
                        QString v = QString::fromLatin1(opt_desc->constraint.string_list[j]);
                        m_capabilities.supported_scan_sides << v;

                        QString lv = v.toLower();
                        if (m_duplex_value_on.isEmpty() && lv.contains("duplex"))
                            m_duplex_value_on = v;
                        if (m_duplex_value_off.isEmpty() && (lv.contains("simplex") || lv.contains("single") || lv.contains("one-sided") || lv.contains("onesided")))
                            m_duplex_value_off = v;
                    }
                }
            }
            else if (strcmp(opt_desc->name, SANE_NAME_SCAN_TL_X) == 0 ||
                     strcmp(opt_desc->name, SANE_NAME_SCAN_TL_Y) == 0 ||
                     strcmp(opt_desc->name, SANE_NAME_SCAN_BR_X) == 0 ||
                     strcmp(opt_desc->name, SANE_NAME_SCAN_BR_Y) == 0)
            {
                has_scan_area = true;
            }
        }

        //Best-effort: if scan-area controls exist, allow auto page size
        if (has_scan_area)
            m_capabilities.supports_auto_page_size = true;

        //Fill in fallback presets when backend does not advertise constraints
        if (m_capabilities.supported_resolutions.isEmpty())
            m_capabilities.supported_resolutions << 75 << 150 << 300 << 600;

        if (m_capabilities.supported_color_modes.isEmpty())
            m_capabilities.supported_color_modes << "Color" << "Gray" << "BW";

        //Log the options that decide page size and paper detection, so a device
        //log shows what the backend exposes without a separate probe run
        logOptionDescriptor(SANE_NAME_PAGE_WIDTH);
        logOptionDescriptor(SANE_NAME_PAGE_HEIGHT);
        logOptionDescriptor(SANE_NAME_SCAN_TL_X);
        logOptionDescriptor(SANE_NAME_SCAN_TL_Y);
        logOptionDescriptor(SANE_NAME_SCAN_BR_X);
        logOptionDescriptor(SANE_NAME_SCAN_BR_Y);
        logOptionDescriptor("scan-area");
        logOptionDescriptor("scan-area-is-valid");
        logOptionDescriptor("quick-format");
        logOptionDescriptor("swcrop");
        logOptionDescriptor("swdeskew");
        logOptionDescriptor("swdespeck");
        logOptionDescriptor("overscan");
        logOptionDescriptor("ald");
        logOptionDescriptor("awd");
        logOptionDescriptor("bgcolor");

        //Page-size detection = device lower-edge (ald) + software width crop
        //(swcrop). Tested with the Fujitsu fi-7160.
        m_capabilities.supports_page_size_detection =
            m_capabilities.supports_auto_feed
            && findOptionIndexByName("ald") >= 0
            && findOptionIndexByName("swcrop") >= 0;
    }

    void
    applyScanParameters(const ScanParameters &params)
    {
        if (!m_handle)
            return;

        Debug(QS("SANE scan params: resolution=%d mode=<%s> depth=%d area=%fx%f auto=%d",
                 params.resolution, CSTR(params.color_mode), params.depth,
                 params.scan_area.width(), params.scan_area.height(),
                 (int)params.auto_page_size));

        //Translate UI intent (ADF/duplex) into backend-specific source/duplex settings
        bool want_adf = params.use_adf;
        bool want_duplex = params.use_adf && params.use_duplex;
        bool will_set_source_duplex = want_duplex && !m_sane_source_adf_duplex.isEmpty();
        bool duplex_encoded_in_source = will_set_source_duplex;

        const QString desired_source = selectSaneSourceString(want_adf, want_duplex);
        QString applied_source_readback;
        QString applied_duplex_readback;
        bool source_set_attempted = false;
        bool duplex_set_attempted = false;

        //Apply well-known SANE options by name
        //SANE: hard cap (100) avoids unbounded probing on broken backends
        for (int i = 1; i < 100; ++i)
        {
            const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, i);
            if (!opt_desc)
                break;

            if (!opt_desc->name)
                continue;

            if ((opt_desc->cap & SANE_CAP_SOFT_SELECT) == 0)
                continue;

            if (strcmp(opt_desc->name, SANE_NAME_SCAN_RESOLUTION) == 0
                && (opt_desc->type == SANE_TYPE_INT || opt_desc->type == SANE_TYPE_FIXED))
            {
                SANE_Status st = SANE_STATUS_GOOD;
                if (opt_desc->type == SANE_TYPE_INT)
                {
                    SANE_Int res = params.resolution;
                    st = sane_control_option(m_handle, i, SANE_ACTION_SET_VALUE, &res, 0);
                }
                else
                {
                    SANE_Fixed res = SANE_FIX(params.resolution);
                    st = sane_control_option(m_handle, i, SANE_ACTION_SET_VALUE, &res, 0);
                }

                if (st != SANE_STATUS_GOOD)
                {
                    Debug(QS("SANE set resolution=%d FAILED: %s",
                             params.resolution, sane_strstatus(st)));
                }
                else
                {
                    int applied = 0;
                    if (opt_desc->type == SANE_TYPE_INT)
                    {
                        SANE_Int v = 0;
                        if (sane_control_option(m_handle, i, SANE_ACTION_GET_VALUE, &v, 0) == SANE_STATUS_GOOD)
                            applied = (int)v;
                    }
                    else
                    {
                        SANE_Fixed v = 0;
                        if (sane_control_option(m_handle, i, SANE_ACTION_GET_VALUE, &v, 0) == SANE_STATUS_GOOD)
                            applied = (int)SANE_UNFIX(v);
                    }
                    Debug(QS("SANE set resolution requested=%d effective=%d",
                             params.resolution, applied));
                }
            }
            else if (strcmp(opt_desc->name, SANE_NAME_SCAN_RESOLUTION) == 0
                     && opt_desc->type == SANE_TYPE_STRING
                     && opt_desc->constraint_type == SANE_CONSTRAINT_STRING_LIST
                     && opt_desc->constraint.string_list)
            {
                const char *chosen = nullptr;
                for (int j = 0; opt_desc->constraint.string_list[j] != 0; ++j)
                {
                    bool ok = false;
                    const int listed = QString::fromLatin1(opt_desc->constraint.string_list[j]).trimmed().toInt(&ok);
                    if (ok && listed == params.resolution)
                    {
                        chosen = opt_desc->constraint.string_list[j];
                        break;
                    }
                }
                if (!chosen)
                {
                    Debug(QS("SANE set resolution=%d FAILED: not in device value list", params.resolution));
                    continue;
                }

                const int max_len = (int)opt_desc->size;
                if (max_len <= 1)
                    continue;
                QByteArray buf(max_len, '\0');
                const QByteArray raw = QByteArray(chosen).trimmed();
                memcpy(buf.data(), raw.constData(), qMin(raw.size(), max_len - 1));
                SANE_Status st = sane_control_option(m_handle, i, SANE_ACTION_SET_VALUE, buf.data(), 0);
                if (st != SANE_STATUS_GOOD)
                {
                    Debug(QS("SANE set resolution=<%s> FAILED: %s", buf.constData(), sane_strstatus(st)));
                }
                else
                {
                    QByteArray rb(max_len, '\0');
                    SANE_Status gt = sane_control_option(m_handle, i, SANE_ACTION_GET_VALUE, rb.data(), 0);
                    const QString applied = (gt == SANE_STATUS_GOOD)
                        ? QString::fromLocal8Bit(rb.constData()).trimmed()
                        : QStringLiteral("?");
                    Debug(QS("SANE set resolution requested=%d effective=<%s>",
                             params.resolution, CSTR(applied)));
                }
            }
            else if (strcmp(opt_desc->name, SANE_NAME_SCAN_MODE) == 0 && opt_desc->type == SANE_TYPE_STRING)
            {
                if (opt_desc->constraint_type != SANE_CONSTRAINT_STRING_LIST)
                    continue;

                const char *target = 0;
                if (params.color_mode == "Color")
                    target = "Color";
                else if (params.color_mode == "Gray")
                    target = "Gray";
                else if (params.color_mode == "BW")
                    target = "Lineart"; //SANE often names BW as Lineart

                if (!target)
                    continue;

                const SANE_String_Const *list = opt_desc->constraint.string_list;
                const char *chosen = 0;
                for (int j = 0; list[j] != 0; ++j)
                {
                    if (strcasecmp(list[j], target) == 0)
                    {
                        chosen = list[j];
                        break;
                    }
                }

                if (!chosen && params.color_mode == "BW")
                {
                    //Some backends use Binary instead of Lineart
                    for (int j = 0; list[j] != 0; ++j)
                    {
                        if (strcasecmp(list[j], "Binary") == 0)
                        {
                            chosen = list[j];
                            break;
                        }
                    }
                }

                if (chosen)
                {
                    //SANE: string options expect writable NUL-terminated buffer
                    char buf[64];
                    strncpy(buf, chosen, sizeof(buf));
                    buf[sizeof(buf) - 1] = 0;
                    SANE_Status st = sane_control_option(m_handle, i, SANE_ACTION_SET_VALUE, buf, 0);
                    if (st != SANE_STATUS_GOOD)
                    {
                        Debug(QS("SANE set mode=<%s> FAILED: %s", buf, sane_strstatus(st)));
                    }
                    else
                    {
                        QString applied_mode;
                        if (getOptionString(SANE_NAME_SCAN_MODE, applied_mode))
                            Debug(QS("SANE set mode requested=<%s> effective=<%s>",
                                     buf, CSTR(applied_mode)));
                    }
                }
            }
            else if (strcmp(opt_desc->name, "depth") == 0)
            {
                if (params.depth <= 0)
                    continue;
                if (opt_desc->cap & SANE_CAP_INACTIVE)
                    continue;

                if (opt_desc->type == SANE_TYPE_INT)
                {
                    setOptionInt("depth", params.depth);
                }
                else if (opt_desc->type == SANE_TYPE_STRING
                         && opt_desc->constraint_type == SANE_CONSTRAINT_STRING_LIST)
                {
                    const QString requested = QString::number(params.depth);
                    if (setOptionString("depth", requested))
                    {
                        QString applied;
                        if (getOptionString("depth", applied))
                            Debug(QS("SANE set depth requested=%d effective=<%s>",
                                     params.depth, CSTR(applied)));
                    }
                }
            }
            else if (strcmp(opt_desc->name, SANE_NAME_SCAN_SOURCE) == 0 && opt_desc->type == SANE_TYPE_STRING)
            {
                if (opt_desc->constraint_type != SANE_CONSTRAINT_STRING_LIST)
                    continue;

                QString chosen = desired_source;
                if (chosen.isEmpty())
                    continue;

                source_set_attempted = true;

                QByteArray raw = chosen.toLocal8Bit();
                int max_len = (int)opt_desc->size;
                if (max_len <= 1)
                    continue;
                if (raw.size() >= max_len)
                    raw.truncate(max_len - 1);

                QByteArray buf(max_len, '\0');
                memcpy(buf.data(), raw.constData(), raw.size());
                buf[max_len - 1] = '\0';
                SANE_Status st = sane_control_option(m_handle, i, SANE_ACTION_SET_VALUE, buf.data(), 0);
                if (st != SANE_STATUS_GOOD)
                    Debug(QS("SANE set source=<%s> FAILED: %s", buf.constData(), sane_strstatus(st)));
                else
                {
                    //Read back the actual value accepted by the backend
                    QByteArray rb(max_len + 1, '\0');
                    SANE_Status gt = sane_control_option(m_handle, i, SANE_ACTION_GET_VALUE, rb.data(), 0);
                    if (gt == SANE_STATUS_GOOD)
                        applied_source_readback = QString::fromLocal8Bit(rb.constData()).trimmed();
                    Debug(QS("SANE set source requested=<%s> effective=<%s>", buf.constData(), CSTR(applied_source_readback)));
                }
            }
            else if (m_duplex_option_index == i)
            {
                //If duplex encoded in source string, avoid double-toggling
                if (will_set_source_duplex)
                    continue;

                duplex_set_attempted = true;

                if (opt_desc->type == SANE_TYPE_BOOL)
                {
                    SANE_Bool v = (want_duplex ? SANE_TRUE : SANE_FALSE);
                    SANE_Status st = sane_control_option(m_handle, i, SANE_ACTION_SET_VALUE, &v, 0);
                    if (st != SANE_STATUS_GOOD)
                        Debug(QS("SANE set duplex=%d FAILED: %s", (int)(v == SANE_TRUE), sane_strstatus(st)));
                    else
                    {
                        SANE_Bool rb = v;
                        SANE_Status gt = sane_control_option(m_handle, i, SANE_ACTION_GET_VALUE, &rb, 0);
                        if (gt == SANE_STATUS_GOOD)
                            applied_duplex_readback = (rb == SANE_TRUE) ? QStringLiteral("true") : QStringLiteral("false");
                        Debug(QS("SANE set duplex requested=%d effective=%s", (int)(v == SANE_TRUE), CSTR(applied_duplex_readback)));
                    }
                }
                else if (opt_desc->type == SANE_TYPE_STRING && opt_desc->constraint_type == SANE_CONSTRAINT_STRING_LIST)
                {
                    QString chosen = want_duplex ? m_duplex_value_on : m_duplex_value_off;
                    if (chosen.isEmpty())
                        continue;

                    QByteArray raw = chosen.toLocal8Bit();
                    int max_len = (int)opt_desc->size;
                    if (max_len <= 1)
                        continue;
                    if (raw.size() >= max_len)
                        raw.truncate(max_len - 1);

                    QByteArray buf(max_len, '\0');
                    memcpy(buf.data(), raw.constData(), raw.size());
                    buf[max_len - 1] = '\0';
                    SANE_Status st = sane_control_option(m_handle, i, SANE_ACTION_SET_VALUE, buf.data(), 0);
                    if (st != SANE_STATUS_GOOD)
                        Debug(QS("SANE set duplex=<%s> FAILED: %s", buf.constData(), sane_strstatus(st)));
                    else
                    {
                        QByteArray rb(max_len + 1, '\0');
                        SANE_Status gt = sane_control_option(m_handle, i, SANE_ACTION_GET_VALUE, rb.data(), 0);
                        if (gt == SANE_STATUS_GOOD)
                            applied_duplex_readback = QString::fromLocal8Bit(rb.constData()).trimmed();
                        Debug(QS("SANE set duplex requested=<%s> effective=<%s>", buf.constData(), CSTR(applied_duplex_readback)));
                    }
                }
            }
        }

        //Log requested vs effective values to diagnose backend quirks
        Debug(QS("SANE applyScanParameters: want_adf=%d want_duplex=%d desired_source=<%s> effective_source=<%s> duplex_in_source=%d duplex_effective=<%s> source_set=%d duplex_set=%d",
                 (int)want_adf,
                 (int)want_duplex,
                 CSTR(desired_source),
             CSTR(applied_source_readback),
             (int)duplex_encoded_in_source,
             CSTR(applied_duplex_readback),
                 (int)source_set_attempted,
                 (int)duplex_set_attempted));
    }

    void
    applyScanArea(const ScanParameters &params)
    {
        if (!m_handle)
            return;

        if (params.detect_page_size)
        {
            //Auto-detect: the scanner stops at the sheet's lower edge (ald) and
            //the driver crops the width to the paper (swcrop). The window is the
            //device maximum; ald ends the scan at the sheet, so no long feed.
            //Tested with the Fujitsu fi-7160.
            setOptionToMax(SANE_NAME_PAGE_WIDTH);
            setOptionToMax(SANE_NAME_PAGE_HEIGHT);
            setOptionValueMm(SANE_NAME_SCAN_TL_X, 0.0);
            setOptionValueMm(SANE_NAME_SCAN_TL_Y, 0.0);
            setOptionToMax(SANE_NAME_SCAN_BR_X);
            setOptionToMax(SANE_NAME_SCAN_BR_Y);
            const bool ald_ok = setOptionBool("ald", true);
            const bool swcrop_ok = setOptionBool("swcrop", true);

            double br_x = 0.0, br_y = 0.0;
            readLengthMm(SANE_NAME_SCAN_BR_X, br_x);
            readLengthMm(SANE_NAME_SCAN_BR_Y, br_y);
            Debug(QS("SANE area: detect ald=%d swcrop=%d window=%.1fx%.1f mm",
                     (int)ald_ok, (int)swcrop_ok, br_x, br_y));
            return;
        }

        //Detection options persist on the open handle; a plain area scan must
        //not inherit ald/swcrop from a previous Auto-detect scan. No-ops on
        //backends without these options.
        setOptionBool("ald", false);
        setOptionBool("swcrop", false);

        //Prefer the backend's named presets; coordinates are the fallback
        const QString preset = namedScanAreaFor(params);
        if (!preset.isEmpty()
            && (setOptionString("scan-area", preset)
                || setOptionString("quick-format", preset)))
        {
            Debug(QS("SANE area preset=<%s> valid=%d",
                     CSTR(preset), (int)scanAreaIsValid()));
            return;
        }

        if (params.auto_page_size)
        {
            //Maximum area: raise the paper size first, otherwise the area range
            //is clamped to the driver's default page (sane-fujitsu defaults to
            //US Letter, so an A4 sheet is cut at 279 mm)
            bool pw_ok = false;
            bool ph_ok = false;
            if (!optionIsInactive(SANE_NAME_PAGE_WIDTH) && !optionIsInactive(SANE_NAME_PAGE_HEIGHT))
            {
                pw_ok = setOptionToMax(SANE_NAME_PAGE_WIDTH);
                ph_ok = setOptionToMax(SANE_NAME_PAGE_HEIGHT);
            }

            const bool tl_x_ok = setOptionValueMm(SANE_NAME_SCAN_TL_X, 0.0);
            const bool tl_y_ok = setOptionValueMm(SANE_NAME_SCAN_TL_Y, 0.0);
            const bool br_x_ok = setOptionToMax(SANE_NAME_SCAN_BR_X);
            const bool br_y_ok = setOptionToMax(SANE_NAME_SCAN_BR_Y);

            double pw = 0.0, ph = 0.0, br_x = 0.0, br_y = 0.0;
            readLengthMm(SANE_NAME_PAGE_WIDTH, pw);
            readLengthMm(SANE_NAME_PAGE_HEIGHT, ph);
            readLengthMm(SANE_NAME_SCAN_BR_X, br_x);
            readLengthMm(SANE_NAME_SCAN_BR_Y, br_y);

            Debug(QS("SANE area: maximum page=%d/%d set=%d/%d/%d/%d applied page=%.1fx%.1f br=%.1fx%.1f mm",
                     (int)pw_ok, (int)ph_ok,
                     (int)tl_x_ok, (int)tl_y_ok, (int)br_x_ok, (int)br_y_ok,
                     pw, ph, br_x, br_y));
            return;
        }

        if (params.scan_area.isEmpty())
            return;

        //Paper size drives the area range and the scanner's centering and
        //double-feed checks; set it before the area so the old page does not
        //limit the new one
        const QString paper = documentSizePaperNameForMm(params.scan_area);
        bool pw_ok = false;
        bool ph_ok = false;
        if (!paper.isEmpty()
            && !optionIsInactive(SANE_NAME_PAGE_WIDTH)
            && !optionIsInactive(SANE_NAME_PAGE_HEIGHT))
        {
            pw_ok = setOptionValueMm(SANE_NAME_PAGE_WIDTH, params.scan_area.width());
            ph_ok = setOptionValueMm(SANE_NAME_PAGE_HEIGHT, params.scan_area.height());
        }

        //Program TL/BR scan area in mm with unit conversion per option descriptor
        //Some backends use inches; handled in setOptionValueMm
        const bool tl_x_ok = setOptionValueMm(SANE_NAME_SCAN_TL_X, 0.0);
        const bool tl_y_ok = setOptionValueMm(SANE_NAME_SCAN_TL_Y, 0.0);
        const bool br_x_ok = setOptionValueMm(SANE_NAME_SCAN_BR_X, params.scan_area.width());
        const bool br_y_ok = setOptionValueMm(SANE_NAME_SCAN_BR_Y, params.scan_area.height());

        double pw = 0.0, ph = 0.0, br_x = 0.0, br_y = 0.0;
        readLengthMm(SANE_NAME_PAGE_WIDTH, pw);
        readLengthMm(SANE_NAME_PAGE_HEIGHT, ph);
        readLengthMm(SANE_NAME_SCAN_BR_X, br_x);
        readLengthMm(SANE_NAME_SCAN_BR_Y, br_y);

        Debug(QS("SANE area requested=<%s> %.1fx%.1f mm page=%d/%d set=%d/%d/%d/%d applied page=%.1fx%.1f br=%.1fx%.1f mm",
                 CSTR(paper), params.scan_area.width(), params.scan_area.height(),
                 (int)pw_ok, (int)ph_ok,
                 (int)tl_x_ok, (int)tl_y_ok, (int)br_x_ok, (int)br_y_ok,
                 pw, ph, br_x, br_y));
    }

    ScanImage
    readImage(bool *cancelled_out, QString *error_out, ReadTermination *termination_out)
    {
        //Read SANE stream into a full-depth ScanImage
        //SANE: some backends stream with unknown lines/bytes_per_line
        if (cancelled_out)
            *cancelled_out = false;
        if (error_out)
            error_out->clear();
        if (termination_out)
            *termination_out = ReadEndedAtEof;

        if (!m_handle)
            return ScanImage();

        //Fetch stream parameters and compute safe strides for backends with missing metadata
        SANE_Parameters parms;
        SANE_Status status = sane_get_parameters(m_handle, &parms);
        if (status != SANE_STATUS_GOOD)
        {
            Debug(QS("sane_get_parameters() FAILED: %d (%s)", status, sane_strstatus(status)));
            return ScanImage();
        }

        Debug(QS("SANE page params: ppl=%d lines=%d bpl=%d depth=%d format=%d",
                 parms.pixels_per_line, parms.lines, parms.bytes_per_line,
                 parms.depth, (int)parms.format));

        //Fallback bytes-per-line math for broken backends
        //SANE: some backends report bytes_per_line==0 during streaming
        auto saneBytesPerLineFallback = [](const SANE_Parameters &p) -> int
        {
            if (p.pixels_per_line <= 0)
                return 0;

            if (p.format == SANE_FRAME_GRAY)
            {
                if (p.depth == 1)
                    return (p.pixels_per_line + 7) / 8; //1-bit mono packed: 8 pixels per byte (rounded up)
                if (p.depth == 8)
                    return p.pixels_per_line; //8-bit gray: 1 byte per pixel
                if (p.depth == 16)
                    return p.pixels_per_line * 2; //16-bit gray: 2 bytes per pixel
                return 0;
            }
            if (p.format == SANE_FRAME_RGB)
            {
                if (p.depth == 8)
                    return p.pixels_per_line * 3; //RGB888 packed: 3 bytes per pixel
                if (p.depth == 16)
                    return p.pixels_per_line * 6; //16-bit per channel RGB: 6 bytes per pixel
                return 0;
            }

            return 0;
        };

        //Some backends report bytes_per_line==0 for streaming reads
        int pixels_per_line = parms.pixels_per_line;
        int sane_bytes_per_line = parms.bytes_per_line;
        if (sane_bytes_per_line <= 0)
            sane_bytes_per_line = saneBytesPerLineFallback(parms);

        //Allocate read buffer and reserve roughly one page
        QByteArray buffer;
        if (sane_bytes_per_line > 0)
            buffer.reserve(sane_bytes_per_line * (parms.lines > 0 ? parms.lines : 1024));

        //Stream until EOF with watchdogs for missing EOF and stalled drivers
        //Some SANE drivers are "insane" and can stall forever without returning EOF or bytes
        //If expected byte count is known and reached, treat that as a complete page even
        //without EOF. Tested with the HP M476, which can deliver a full frame but never
        //return SANE_STATUS_EOF for that page
        //If no data arrives for too long, time out and request sane_cancel() cleanup (see QSCAN_SANE_READ_INACTIVITY_TIMEOUT_MS)
        QElapsedTimer inactivity;
        inactivity.start();

        const qint64 inactivity_timeout_ms = m_read_inactivity_timeout_ms;

        const qint64 expected_bytes = (parms.lines > 0 && sane_bytes_per_line > 0)
                                          ? (qint64)sane_bytes_per_line * (qint64)parms.lines
                                          : 0;

        //If supported by the backend, use sane_get_select_fd() to avoid blocking forever in sane_read()
        //This allows us to enforce the existing inactivity timeout even when the driver would otherwise block
        SANE_Int select_fd = -1;
        const bool have_select_fd = sane_get_select_fd
            && (sane_get_select_fd(m_handle, &select_fd) == SANE_STATUS_GOOD) && (select_fd >= 0);

        auto makeReadTimeoutError = [inactivity_timeout_ms](QString *out)
        {
            if (!out)
                return;
            *out = QStringLiteral("Timed out while reading scan data (no progress for %1 ms). You can adjust this via QSCAN_SANE_READ_INACTIVITY_TIMEOUT_MS.")
                       .arg(inactivity_timeout_ms);
        };

        while (true)
        {
            if (m_cancel_requested.load())
            {
                if (cancelled_out)
                    *cancelled_out = true;
                if (termination_out)
                    *termination_out = ReadNeedsCancelCleanup;
                return ScanImage();
            }

            if (have_select_fd && inactivity_timeout_ms > 0)
            {
                const qint64 remaining_ms = inactivity_timeout_ms - inactivity.elapsed();
                if (remaining_ms <= 0)
                {
                    Debug(QS("SANE read timeout: no progress for %lld ms; forcing cancel",
                             (long long)inactivity_timeout_ms));
                    makeReadTimeoutError(error_out);
                    if (termination_out)
                        *termination_out = ReadNeedsCancelCleanup;
                    return ScanImage();
                }

                pollfd pfd;
                pfd.fd = (int)select_fd;
                pfd.events = POLLIN;
                pfd.revents = 0;

                //Poll in small slices so cancel requests are handled promptly
                const int slice_ms = (int)std::min<qint64>(remaining_ms, 250);
                const int pr = ::poll(&pfd, 1, slice_ms);
                if (pr == 0)
                    continue;
                if (pr < 0)
                {
                    if (errno == EINTR)
                        continue;
                    Debug(QS("SANE poll(select_fd=%d) FAILED: errno=%d", (int)select_fd, errno));
                    //Fall back to direct sane_read()
                }
            }

            //Read in chunks; 32 KiB keeps overhead low without huge stack buffers
            char chunk[32 * 1024];
            SANE_Int len = 0;
            status = sane_read(m_handle, (SANE_Byte*)chunk, sizeof(chunk), &len);

            if (status == SANE_STATUS_EOF)
                break;

            if (status != SANE_STATUS_GOOD)
            {
                Debug(QS("sane_read() FAILED: %d (%s)", status, sane_strstatus(status)));
                if (error_out)
                    *error_out = QStringLiteral("Failed to read image data: %1").arg(sane_strstatus(status));
                if (termination_out)
                    *termination_out = ReadNeedsCancelCleanup;
                return ScanImage();
            }

            if (len > 0)
            {
                buffer.append(chunk, (int)len);
                inactivity.restart();

                if (expected_bytes > 0 && (qint64)buffer.size() >= expected_bytes)
                {
                    Debug(QS("SANE read: reached expected bytes without EOF: got=%lld expected=%lld",
                             (long long)buffer.size(), (long long)expected_bytes));

                    //Try to drain the pending EOF from the backend
                    //Some drivers (HP hpaio) deliver all frame bytes but defer
                    //the EOF status to the next sane_read(). Without this drain
                    //the SANE state machine stays in "reading" and the next
                    //sane_start() for duplex/ADF fails with IO error.
                    bool got_eof = false;
                    for (int drain = 0; drain < 8; ++drain)
                    {
                        char drain_buf[4096];
                        SANE_Int drain_len = 0;
                        SANE_Status ds = sane_read(m_handle, (SANE_Byte*)drain_buf, sizeof(drain_buf), &drain_len);
                        if (ds == SANE_STATUS_EOF)
                        {
                            got_eof = true;
                            break;
                        }
                        if (ds != SANE_STATUS_GOOD || drain_len <= 0)
                            break;
                        //Backend sent extra bytes beyond expected; absorb but don't grow image
                    }

                    if (got_eof)
                    {
                        Debug(QS("SANE read: drained EOF after expected bytes"));
                        if (termination_out)
                            *termination_out = ReadEndedAtEof;
                    }
                    else
                    {
                        Debug(QS("SANE read: no EOF after drain; forcing page end"));
                        if (termination_out)
                            *termination_out = ReadEndedWithoutEof;
                    }
                    break;
                }
            }
            else
            {
                if (inactivity_timeout_ms > 0 && inactivity.elapsed() > inactivity_timeout_ms)
                {
                    Debug(QS("SANE read timeout: no progress for %lld ms; forcing cancel",
                             (long long)inactivity_timeout_ms));
                    makeReadTimeoutError(error_out);
                    if (termination_out)
                        *termination_out = ReadNeedsCancelCleanup;
                    return ScanImage();
                }
            }
        }

        //If lines is unknown, infer from total bytes
        int lines = parms.lines;
        if (lines <= 0 && sane_bytes_per_line > 0)
            lines = buffer.size() / sane_bytes_per_line;

        //Query effective DPI
        //SANE: hard cap (100) avoids unbounded probing on broken backends
        int resolution = 300;
        for (int i = 1; i < 100; ++i)
        {
            const SANE_Option_Descriptor *opt_desc = sane_get_option_descriptor(m_handle, i);
            if (!opt_desc)
                break;
            if (opt_desc->name && strcmp(opt_desc->name, SANE_NAME_SCAN_RESOLUTION) == 0)
            {
                SANE_Int res_value;
                if (sane_control_option(m_handle, i, SANE_ACTION_GET_VALUE, &res_value, 0) == SANE_STATUS_GOOD)
                    resolution = res_value;
                break;
            }
        }

        if (lines <= 0 || pixels_per_line <= 0)
            return ScanImage();

        //Validate the packed SANE buffer and copy into full-depth ScanImage
        ScanImage::Format format = ScanImage::Format();
        int channels = 0;
        bool convert_lineart = false;

        if (parms.format == SANE_FRAME_GRAY)
        {
            if (parms.depth == 1)
            {
                format = ScanImage::FormatGray | ScanImage::FormatBits8;
                channels = 1;
                convert_lineart = true;
            }
            else if (parms.depth == 8 || parms.depth == 16)
            {
                format = ScanImage::FormatGray
                    | (parms.depth == 16 ? ScanImage::FormatBits16 : ScanImage::FormatBits8);
                channels = 1;
            }
        }
        else if (parms.format == SANE_FRAME_RGB)
        {
            if (parms.depth == 8 || parms.depth == 16)
            {
                format = ScanImage::FormatRgb
                    | (parms.depth == 16 ? ScanImage::FormatBits16 : ScanImage::FormatBits8);
                channels = 3;
            }
        }

        if (channels <= 0)
        {
            Debug(QS("Unsupported SANE image parameters: format=%d depth=%d pixels_per_line=%d lines=%d bytes_per_line=%d",
                     parms.format, parms.depth, pixels_per_line, lines, parms.bytes_per_line));
            return ScanImage();
        }

        const int src_stride = sane_bytes_per_line;
        if (src_stride <= 0)
        {
            Debug(QS("SANE reported invalid bytes_per_line=%d; cannot decode", parms.bytes_per_line));
            return ScanImage();
        }

        //Minimum sane row size (packed)
        //if a backend claims smaller stride, decoding would read past rows
        const int min_src_row_bytes = saneBytesPerLineFallback(parms);
        if (min_src_row_bytes > 0 && src_stride < min_src_row_bytes)
        {
            Debug(QS("SANE bytes_per_line too small: %d < %d (format=%d depth=%d)",
                     src_stride, min_src_row_bytes, parms.format, parms.depth));
            return ScanImage();
        }

        //Expect at least full packed rows in the SANE buffer
        const qint64 required_src_bytes = (qint64)src_stride * (qint64)lines;
        if ((qint64)buffer.size() < required_src_bytes)
        {
            Debug(QS("SANE image buffer short: got=%lld need=%lld (stride=%d lines=%d)",
                     (long long)buffer.size(), (long long)required_src_bytes, src_stride, lines));
            return ScanImage();
        }

        const int out_bytes_per_sample = format.testFlag(ScanImage::FormatBits16) ? 2 : 1;
        const int dst_pixel_row_bytes = pixels_per_line * channels * out_bytes_per_sample;
        const qint64 dst_size = (qint64)dst_pixel_row_bytes * (qint64)lines;
        if (dst_pixel_row_bytes <= 0 || dst_size <= 0 || dst_size > 2147483647LL)
        {
            Debug(QS("SANE image too large to buffer: row_bytes=%d lines=%d bytes=%lld",
                     dst_pixel_row_bytes, lines, (long long)dst_size));
            return ScanImage();
        }

        if (min_src_row_bytes > 0 && src_stride != min_src_row_bytes)
        {
            Debug(QS("SANE stride info: src_stride=%d (reported=%d min=%d) dst_row_bytes=%d format=%d depth=%d",
                     src_stride, parms.bytes_per_line, min_src_row_bytes, dst_pixel_row_bytes, parms.format, parms.depth));
        }

        QByteArray dst_data;
        dst_data.resize((int)dst_size);
        const uchar *src = reinterpret_cast<const uchar *>(buffer.constData());
        uchar *dst = reinterpret_cast<uchar *>(dst_data.data());

        if (convert_lineart)
        {
            for (int y = 0; y < lines; ++y)
            {
                const uchar *src_row = src + y * src_stride;
                uchar *dst_row = dst + y * dst_pixel_row_bytes;
                for (int x = 0; x < pixels_per_line; ++x)
                {
                    //SANE 1-bit is usually MSB-first within each byte
                    const int byte_index = x / 8;
                    const int bit_index = 7 - (x % 8);
                    const bool bit = (src_row[byte_index] >> bit_index) & 1;
                    //For lineart scans, set bits normally mean ink/black content
                    dst_row[x] = bit ? 0 : 255;
                }
            }
        }
        else
        {
            //SANE 16-bit samples are host byte order; raw copy preserves values
            for (int y = 0; y < lines; ++y)
            {
                std::memcpy(dst + y * dst_pixel_row_bytes,
                            src + y * src_stride,
                            (size_t)dst_pixel_row_bytes);
            }
        }

        ScanImage image = ScanImage::fromSamples(format, pixels_per_line, lines, dst_data);
        if (image.isNull())
        {
            Debug(QS("SANE image decode failed: format=%d depth=%d pixels=%d lines=%d",
                     parms.format, parms.depth, pixels_per_line, lines));
            return ScanImage();
        }
        return image;
    }
};

std::unique_ptr<ScannerBackend>
createScannerBackend_SANE()
{
    return std::unique_ptr<ScannerBackend>(new SaneScannerBackend());
}

bool
enumerateDevices_SANE(QList<ScanDeviceInfo> &devices);

QList<ScanDeviceInfo>
enumerateDevices_SANE()
{
    //Collect devices via failure-aware overload
    QList<ScanDeviceInfo> devices;
    enumerateDevices_SANE(devices);
    return devices;
}

static bool
probeSaneBackendsDlopen()
{
    //Probe common SANE backends to detect lib symbol mismatches in AppImage mode
    //Returns true if at least one backend loads successfully
    //
    //Why this check exists: SANE hides backend dlopen failures
    //When libsane-hpaio.so fails to load (e.g. wrong libcrypto version), SANE does not
    //report an error - it silently skips the backend and returns 0 devices with SUCCESS.
    //This makes it impossible to distinguish "no hardware" from "backend lib mismatch".
    //
    //Original error this detects (AppImage bundling conflicting libs):
    //"SANE host setup: dlopen backend <hpaio>: FAILED: /tmp/.mount_QScan-*/usr/lib/libcrypto.so.3: version `OPENSSL_3.3.0' not found (required by /lib64/libssl.so.3)"
    //
    //Root cause: If jpeg/openssl/tiff libs are bundled in AppImage, host SANE backends
    //loaded via dlopen() bind against AppImage libs first (via LD_LIBRARY_PATH),
    //then fail with unresolved versioned symbols:
    //libsane-hpaio.so: OPENSSL_3.3.0 not found via AppImage libcrypto/libssl
    //libsane-airscan.so: LIBJPEG_6.2 symbol mismatch via libtiff/libjpeg chain

    const QStringList probe_backends = {QStringLiteral("hpaio"), QStringLiteral("airscan")};
    const QStringList backend_dirs =
    {
        QStringLiteral("/usr/lib/sane"),
        QStringLiteral("/usr/lib64/sane"),
    };

    int probed = 0;
    int loadable = 0;

    for (const QString &backend_name : probe_backends)
    {
        const QString backend_lib = QStringLiteral("libsane-") + backend_name + QStringLiteral(".so");
        QString found_path;

        for (const QString &dir_path : backend_dirs)
        {
            const QDir d(dir_path);
            if (!d.exists())
                continue;

            const QStringList matches = d.entryList(QStringList() << (backend_lib + QStringLiteral("*")), QDir::Files);
            if (!matches.isEmpty())
            {
                found_path = d.filePath(matches[0]);
                break;
            }
        }

        if (found_path.isEmpty())
            continue;

        probed++;
        dlerror();
        void *h = dlopen(found_path.toLocal8Bit().constData(), RTLD_NOW | RTLD_LOCAL);
        if (h)
        {
            loadable++;
            Debug(QS("SANE dlopen probe: <%s> OK", CSTR(found_path)));
            dlclose(h);
            break;
        }
        else
        {
            const char *err = dlerror();
            Debug(QS("SANE dlopen probe: <%s> FAILED: %s", CSTR(found_path), err ? err : "unknown"));
        }
    }

    if (probed > 0 && loadable == 0)
    {
        Debug(QS("SANE dlopen probe: %d backend(s) probed, none loadable", probed));
        return false;
    }

    if (probed > 0)
        Debug(QS("SANE dlopen probe: OK (%d/%d loadable)", loadable, probed));

    return true;
}

static bool
convertSaneDevicesToList(const SANE_Device **device_list, QList<ScanDeviceInfo> &devices)
{
    //Convert SANE device array to QList
    int count = 0;
    while (device_list[count])
        ++count;

    Debug(QS("sane_get_devices(): %d device(s)", count));

    for (int i = 0; device_list[i]; ++i)
    {
        const SANE_Device *dev = device_list[i];
        QString name = QString::fromLatin1(dev->name);
        QString desc = QString::fromLatin1(dev->model);
        if (!desc.isEmpty() && dev->vendor && dev->vendor[0])
            desc = QString::fromLatin1(dev->vendor) + " " + desc;

        Debug(QS("SANE device [%d]: name=<%s> vendor=<%s> model=<%s> type=<%s>",
                 i,
                 dev->name ? dev->name : "",
                 dev->vendor ? dev->vendor : "",
                 dev->model ? dev->model : "",
                 dev->type ? dev->type : ""));

        devices.append(ScanDeviceInfo(name, desc, ScanDeviceType::SCANNER));
    }

    return true;
}

//Enumerate SANE devices via helper process (AppImage mode)
//The helper runs with sanitized LD_LIBRARY_PATH so host SANE backends load
//against their matching host libs instead of AppImage-bundled copies.
//Returns: 1=success, 0=failed, -1=helper not available (fall back to in-process)
static int
enumerateDevicesViaHelper(QList<ScanDeviceInfo> &devices)
{
    //Locate helper binary next to main binary inside AppImage
    const QByteArray appdir = appImageDir();
    if (appdir.isEmpty())
        return -1;

    const QString helper_path = QString::fromLocal8Bit(appdir) + QStringLiteral("/usr/bin/qscan-sane-helper");
    if (!QFileInfo::exists(helper_path))
    {
        Debug(QS("SANE helper not found at <%s>", CSTR(helper_path)));
        return -1;
    }

    //Build sanitized environment: strip AppImage lib paths from LD_LIBRARY_PATH
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QByteArray orig_ld = qgetenv("LD_LIBRARY_PATH");
    QByteArray sanitized;
    QList<QByteArray> removed;
    bool appdir_available = false;
    sanitizeLdLibraryPathForSane(orig_ld, sanitized, removed, appdir_available);

    if (!removed.isEmpty())
    {
        Debug(QS("SANE helper: stripped %d AppImage path(s) from LD_LIBRARY_PATH", (int)removed.size()));
        if (sanitized.isEmpty())
            env.remove(QStringLiteral("LD_LIBRARY_PATH"));
        else
            env.insert(QStringLiteral("LD_LIBRARY_PATH"), QString::fromLocal8Bit(sanitized));
    }

    //Launch helper
    QProcess proc;
    proc.setProcessEnvironment(env);
    proc.start(helper_path, {QStringLiteral("enumerate")});

    if (!proc.waitForFinished(30000))
    {
        Debug(QS("SANE helper timed out after 30s"));
        proc.kill();
        proc.waitForFinished(3000);
        return 0;
    }

    //Log stderr from helper (diagnostics)
    const QByteArray helper_stderr = proc.readAllStandardError().trimmed();
    if (!helper_stderr.isEmpty())
        Debug(QS("SANE helper stderr: %s", helper_stderr.constData()));

    const int exitCode = proc.exitCode();
    Debug(QS("SANE helper: exit code %d", exitCode));

    if (exitCode != 0)
    {
        switch (exitCode)
        {
            case 10:
                Debug(QS("SANE helper: libsane.so.1 not found on host"));
                break;
            case 11:
                Debug(QS("SANE helper: sane_init() failed"));
                break;
            case 12:
                Debug(QS("SANE helper: sane_get_devices() failed"));
                break;
        }
        return 0;
    }

    //Parse device list from stdout (tab-separated: name, vendor, model, type)
    const QByteArray output = proc.readAllStandardOutput();
    const QList<QByteArray> lines = output.split('\n');

    for (const QByteArray &line : lines)
    {
        if (line.trimmed().isEmpty())
            continue;

        const QList<QByteArray> fields = line.split('\t');
        if (fields.size() < 4)
            continue;

        const QString name = QString::fromLocal8Bit(fields[0]);
        const QString vendor = QString::fromLocal8Bit(fields[1]);
        const QString model = QString::fromLocal8Bit(fields[2]);

        QString desc = model;
        if (!vendor.isEmpty())
            desc = vendor + QStringLiteral(" ") + model;

        Debug(QS("SANE helper device: name=<%s> vendor=<%s> model=<%s>",
                 CSTR(name), CSTR(vendor), CSTR(model)));

        devices.append(ScanDeviceInfo(name, desc, ScanDeviceType::SCANNER));
    }

    Debug(QS("SANE helper: %d device(s) enumerated", devices.size()));
    return 1;
}

bool
enumerateDevices_SANE(QList<ScanDeviceInfo> &devices)
{
    //Reset output container
    devices.clear();

    //In AppImage mode, use helper process for clean SANE backend loading
    //The helper runs without AppImage lib paths so host SANE backends find
    //their matching host OpenSSL/JPEG/TIFF instead of bundled versions
    if (!appImageDir().isEmpty())
    {
        int hr = enumerateDevicesViaHelper(devices);
        if (hr == 1)
            return true;
        if (hr == 0)
            return false;
        //hr == -1: helper not available, fall through to in-process path
        Debug(QS("SANE helper not available, falling back to in-process enumeration"));
    }

    //Log basic SANE env context
    const QByteArray sane_config_dir = qgetenv("SANE_CONFIG_DIR");
    if (!sane_config_dir.isEmpty())
        Debug(QS("SANE_CONFIG_DIR=<%s>", sane_config_dir.constData()));

    //Enter shared SANE init scope
    struct SaneRefGuard
    {
        bool ok;
        SaneRefGuard() : ok(false)
        {
            g_sane_ref_count++;
            if (g_sane_ref_count == 1)
                enterSaneEnvIfNeeded();
            ok = ensureSaneInitialized();
            if (!ok)
            {
                g_sane_ref_count--;
                if (g_sane_ref_count < 0)
                    g_sane_ref_count = 0;
                maybeSaneExit();
                leaveSaneEnvIfNeeded();
            }
        }
        ~SaneRefGuard()
        {
            if (!ok)
                return;
            g_sane_ref_count--;
            if (g_sane_ref_count < 0)
                g_sane_ref_count = 0;
            maybeSaneExit();
            leaveSaneEnvIfNeeded();
        }
    } guard;

    //Abort when SANE init scope failed
    if (!guard.ok)
    {
        Debug(QS("SANE enumeration aborted: sane_init() failed; returning 0 devices"));
        return false;
    }

    //Log host diagnostics without probing
    logSaneHostSetupForDebug();

    //Query device list from SANE backend
    const SANE_Device **device_list = 0;
    SANE_Status status = sane_get_devices(&device_list, SANE_FALSE);

    //Fail on backend query errors
    if (status != SANE_STATUS_GOOD)
    {
        Debug(QS("SANE enumeration FAILED: sane_get_devices() failed: %d (%s); device count unknown", status, sane_strstatus(status)));
        return false;
    }

    //Fail on invalid backend response
    if (!device_list)
    {
        Debug(QS("sane_get_devices() returned GOOD but device_list is null"));
        return false;
    }

    //Check device count
    int count = 0;
    while (device_list[count])
        ++count;

    Debug(QS("sane_get_devices(): %d device(s)", count));

    //When 0 devices returned in AppImage mode, run dlopen probe to detect lib mismatch
    //SANE returns SUCCESS with 0 devices when backends fail to load - this distinguishes
    //that failure mode from "no hardware present"
    if (count == 0)
    {
        const QByteArray appdir_raw = appImageDir();
        if (!appdir_raw.isEmpty())
        {
            Debug(QS("SANE enumeration: 0 devices in AppImage mode, running backend dlopen probe"));

            if (!probeSaneBackendsDlopen())
            {
                Debug(QS("SANE enumeration failed: backend dlopen probe failed (lib mismatch likely)"));
                return false;
            }
        }

        Debug(QS("SANE enumeration OK: sane_get_devices() returned 0 devices"));
    }

    //Convert SANE devices to output list
    if (!convertSaneDevicesToList(device_list, devices))
        return false;

    return true;
}
