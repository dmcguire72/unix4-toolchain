#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>
#include <wctype.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#define BUF_SIZE 32768

#define V4_NAME_MAX 14

static wchar_t guestRoot[BUF_SIZE];

static bool is_drive_path(const wchar_t *s)
{
    return s[0] && s[1] == L':' && ((s[2] == L'\\') || (s[2] == L'/'));
}

static bool append(wchar_t *dst, size_t size, const wchar_t *src)
{
    size_t used = wcslen(dst);
    size_t len = wcslen(src);

    if (used + len >= size)
    {
        return false;
    }

    wcscat_s(dst, size, src);
    return true;
}

static void normalize_slashes(wchar_t *s)
{
    for (; *s; s++)
    {
        if (*s == L'\\')
        {
            *s = L'/';
        }
    }
}

static bool format(wchar_t *dst, size_t size, const wchar_t *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    int n = _vsnwprintf_s(dst, size, _TRUNCATE, fmt, ap);
    va_end(ap);

    return n >= 0;
}

static bool is_slash(wchar_t c)
{
    return c == L'\\' || c == L'/';
}

static bool is_unc(const wchar_t *s)
{
    if (!is_slash(s[0]) || s[1] != s[0] || !s[2] || is_slash(s[2]))
    {
        return false;
    }

    const wchar_t *share = wcspbrk(s + 2, L"\\/");

    return share && share[1] && !is_slash(share[1]);
}

static bool exists(const wchar_t *path)
{
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static bool names_host_file(const wchar_t *path)
{
    static wchar_t parent[BUF_SIZE];

    if (exists(path))
    {
        return true;
    }

    if (!format(parent, BUF_SIZE, L"%ls", path))
    {
        return false;
    }

    wchar_t *end = NULL;

    for (wchar_t *p = parent; *p; p++)
    {
        if (is_slash(*p))
        {
            end = p;
        }
    }

    if (!end || end == parent)
    {
        return false;
    }

    *end = L'\0';

    DWORD attr = GetFileAttributesW(parent);

    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

static void v4_alias(const char *name, char out[15])
{
    size_t n = strlen(name), blen, elen = 0, plen;
    const char *dot = strrchr(name, '.');
    uint32_t h = 2166136261u;
    size_t i;
    char ext[5] = "";

    if (n <= V4_NAME_MAX)
    {
        memcpy(out, name, n + 1);
        return;
    }

    for (i = 0; i < n; i++)
    {
        h ^= (unsigned char)name[i];
        h *= 16777619u;
    }

    h &= 0xffffff;
    blen = n;

    if (dot && dot != name)
    {
        elen = strlen(dot);

        if (elen <= 4)
        {
            memcpy(ext, dot, elen + 1);
            blen = (size_t)(dot - name);
        }
        else
        {
            elen = 0;
        }
    }

    plen = 14 - 1 - 6 - elen;

    if (plen > blen)
    {
        plen = blen;
    }

    for (i = 0; i < plen; i++)
    {
        unsigned char c = name[i];
        out[i] = (c > ' ' && c < 0177 && c != '/' && c != '~') ? (char)c : '_';
    }

    snprintf(out + plen, 15 - plen, "~%06x%s", (unsigned)h, ext);
}

static bool append_component(wchar_t *dst, size_t size, const wchar_t *c, size_t n)
{
    static wchar_t tmp[BUF_SIZE];
    char utf8[BUF_SIZE * 3];
    char alias[16];
    wchar_t walias[16];

    if (n == 0)
    {
        return true;
    }

    if (n >= BUF_SIZE)
    {
        return false;
    }

    memcpy(tmp, c, n * sizeof(wchar_t));
    tmp[n] = L'\0';

    int bytes = WideCharToMultiByte(CP_UTF8, 0, tmp, -1, utf8, (int)sizeof utf8, NULL, NULL);

    if (bytes <= 0 || (size_t)bytes - 1 <= V4_NAME_MAX)
    {
        return append(dst, size, tmp);
    }

    v4_alias(utf8, alias);

    if (MultiByteToWideChar(CP_UTF8, 0, alias, -1, walias, 16) <= 0)
    {
        return false;
    }

    return append(dst, size, walias);
}

static bool alias_components(const wchar_t *in, wchar_t *out, size_t size)
{
    out[0] = L'\0';

    while (*in)
    {
        if (*in == L'/')
        {
            wchar_t sep[2] = { L'/', L'\0' };

            if (!append(out, size, sep))
            {
                return false;
            }

            in++;
            continue;
        }

        const wchar_t *end = wcschr(in, L'/');
        size_t n = end ? (size_t)(end - in) : wcslen(in);

        if (!append_component(out, size, in, n))
        {
            return false;
        }

        in += n;
    }

    return true;
}

static void set_guest_root(const wchar_t *dir)
{
    static wchar_t full[BUF_SIZE];

    guestRoot[0] = L'\0';

    DWORD len = GetFullPathNameW(dir, BUF_SIZE, full, NULL);

    if (!len || len >= BUF_SIZE)
    {
        return;
    }

    normalize_slashes(full);

    const wchar_t *p = full;

    if (wcsncmp(p, L"//?/", 4) == 0 && p[4] && p[5] == L':')
    {
        p += 4;
    }

    size_t n = wcslen(p);

    while (n > 0 && p[n - 1] == L'/')
    {
        n--;
    }

    if (n && n < BUF_SIZE)
    {
        memcpy(guestRoot, p, n * sizeof(wchar_t));
        guestRoot[n] = L'\0';
    }
}

static const wchar_t *inside_guest_root(const wchar_t *path)
{
    size_t n = wcslen(guestRoot);

    if (!n || _wcsnicmp(path, guestRoot, n) != 0 || (path[n] && path[n] != L'/'))
    {
        return NULL;
    }

    return path + n;
}

static bool to_guest_raw(const wchar_t *input, wchar_t *output, size_t outputSize)
{
    static wchar_t absolute[BUF_SIZE];

    DWORD len = GetFullPathNameW(input, BUF_SIZE, absolute, NULL);

    if (!len || len >= BUF_SIZE)
    {
        return false;
    }

    normalize_slashes(absolute);

    const wchar_t *path = absolute;

    if (wcsncmp(path, L"//?/UNC/", 8) == 0)
    {
        static wchar_t unc[BUF_SIZE];

        if (!format(unc, BUF_SIZE, L"//%ls", path + 8))
        {
            return false;
        }

        wcscpy_s(absolute, BUF_SIZE, unc);
        path = absolute;
    }
    else if (wcsncmp(path, L"//?/", 4) == 0 && path[4] && path[5] == L':')
    {
        path += 4;
    }

    const wchar_t *rest = inside_guest_root(path);

    if (rest)
    {
        return format(output, outputSize, L"%ls", *rest ? rest : L"/");
    }

    if (path[0] && path[1] == L':')
    {
        return format(output, outputSize, L"/host/%lc%ls",
            towlower(path[0]), path + 2);
    }

    if (path[0] == L'/' && path[1] == L'/')
    {
        return format(output, outputSize, L"/host/unc%ls", path + 1);
    }

    return false;
}

static bool to_host_path(const wchar_t *input, wchar_t *output, size_t outputSize)
{
    static wchar_t raw[BUF_SIZE];

    return to_guest_raw(input, raw, BUF_SIZE) &&
        alias_components(raw, output, outputSize);
}

static bool is_path_start(const wchar_t *s)
{
    return is_drive_path(s) || is_unc(s) || s[0] == L'/' ||
        (s[0] == L'\\' && exists(s));
}

static bool translate_embedded(const wchar_t *arg, const wchar_t *value,
    wchar_t *output, size_t outputSize)
{
    static wchar_t translated[BUF_SIZE];
    static wchar_t slashed[BUF_SIZE];
    size_t prefix = (size_t)(value - arg);

    if (is_drive_path(value) || is_unc(value) || (value[0] == L'\\' && exists(value)))
    {
        if (!to_host_path(value, translated, BUF_SIZE))
        {
            return false;
        }
    }
    else
    {
        if (!format(slashed, BUF_SIZE, L"%ls", value))
        {
            return false;
        }

        if (!alias_components(slashed, translated, BUF_SIZE))
        {
            return false;
        }
    }

    return format(output, outputSize, L"%.*ls%ls", (int)prefix, arg, translated);
}

static const wchar_t *find_embedded_root(const wchar_t *arg)
{
    static wchar_t slashed[BUF_SIZE];
    size_t n = wcslen(guestRoot);

    if (!n || !format(slashed, BUF_SIZE, L"%ls", arg))
    {
        return NULL;
    }

    normalize_slashes(slashed);

    for (const wchar_t *p = slashed; *p; p++)
    {
        if (_wcsnicmp(p, guestRoot, n) == 0 && (p[n] == L'\0' || p[n] == L'/') &&
            (p == slashed || !iswalnum(p[-1])))
        {
            return arg + (p - slashed);
        }
    }

    return NULL;
}

static bool transform_argument(const wchar_t *arg, wchar_t *output, size_t outputSize)
{
    static const wchar_t *const path_options[] = {
        L"-I", L"-L", L"-B", L"-F", L"-isystem", L"-iquote", L"-include",
        L"-imacros", L"-idirafter", L"-iprefix", L"-iwithprefix",
        L"-iwithprefixbefore"
    };

    static wchar_t slashed[BUF_SIZE];
    static wchar_t full[BUF_SIZE];

    if (is_drive_path(arg) || is_unc(arg) ||
        (arg[0] == L'\\' && exists(arg)))
    {
        return to_host_path(arg, output, outputSize);
    }

    if (arg[0] == L'/')
    {
        return alias_components(arg, output, outputSize);
    }

    const wchar_t *equals = wcschr(arg, L'=');

    if (equals && is_path_start(equals + 1))
    {
        return translate_embedded(arg, equals + 1, output, outputSize);
    }

    for (size_t i = 0; i < sizeof path_options / sizeof path_options[0]; i++)
    {
        size_t len = wcslen(path_options[i]);

        if (wcsncmp(arg, path_options[i], len) != 0)
        {
            continue;
        }

        const wchar_t *value = arg + len;

        if (is_path_start(value))
        {
            return translate_embedded(arg, value, output, outputSize);
        }

        if (!format(slashed, BUF_SIZE, L"%ls", value))
        {
            return false;
        }

        if (wcschr(slashed, L'\\') && names_host_file(slashed))
        {
            normalize_slashes(slashed);
        }

        return format(output, outputSize, L"%.*ls", (int)len, arg) &&
            alias_components(slashed, full, BUF_SIZE) &&
            append(output, outputSize, full);
    }

    const wchar_t *root = find_embedded_root(arg);

    if (root)
    {
        return translate_embedded(arg, root, output, outputSize);
    }

    if (!format(slashed, BUF_SIZE, L"%ls", arg))
    {
        return false;
    }

    if (arg[0] != L'-' && !wcschr(arg, L' ') &&
        (wcschr(arg, L'/') || wcschr(arg, L'\\')) && names_host_file(arg))
    {
        DWORD len = GetFullPathNameW(arg, BUF_SIZE, full, NULL);

        if (len && len < BUF_SIZE)
        {
            normalize_slashes(full);

            const wchar_t *rest = inside_guest_root(full);

            if (rest)
            {
                return format(slashed, BUF_SIZE, L"%ls", *rest ? rest : L"/") &&
                    alias_components(slashed, output, outputSize);
            }
        }

        normalize_slashes(slashed);
    }

    if ((arg[0] != L'-' && !wcschr(arg, L' ')) || exists(arg))
    {
        return alias_components(slashed, output, outputSize);
    }

    return format(output, outputSize, L"%ls", arg);
}

static bool takes_value(const wchar_t *arg)
{
    return !wcscmp(arg, L"-r") || !wcscmp(arg, L"-o") ||
        !wcscmp(arg, L"--chdir") || !wcscmp(arg, L"--uid");
}

static BOOL WINAPI ignore_interrupt(DWORD type)
{
    return type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT;
}

static bool append_quoted(wchar_t *cmd, size_t size, const wchar_t *arg)
{
    if (!append(cmd, size, L"\""))
    {
        return false;
    }

    size_t slashes = 0;

    for (const wchar_t *p = arg; ; p++) {
        if (*p == L'\\')
        {
            slashes++;
            continue;
        }

        if (*p == L'"')
        {
            for (size_t i = 0; i < slashes * 2 + 1; i++) 
            {
                if (!append(cmd, size, L"\\"))
                {
                    return false;
                }
            }

            if (!append(cmd, size, L"\""))
            {
                return false;
            }

            slashes = 0;
            continue;
        }

        if (*p == L'\0') {
            for (size_t i = 0; i < slashes * 2; i++) 
            {
                if (!append(cmd, size, L"\\"))
                {
                    return false;
                }
            }

            break;
        }

        for (size_t i = 0; i < slashes; i++) 
        {
            if (!append(cmd, size, L"\\")) 
            {
                return false;
            }
        }

        slashes = 0;

        wchar_t ch[2] = { *p, L'\0' };

        if (!append(cmd, size, ch))
        {
            return false;
        }
    }

    return append(cmd, size, L"\"");
}

int main(void)
{
    int argc;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    if (!argv)
        return 1;

    static wchar_t modulePath[BUF_SIZE];
    static wchar_t exePath[BUF_SIZE];
    static wchar_t sysPath[BUF_SIZE];
    static wchar_t resolvedSys[BUF_SIZE];
    static wchar_t commandLine[BUF_SIZE];
    static wchar_t transformed[BUF_SIZE];

    DWORD len = GetModuleFileNameW(NULL, modulePath, BUF_SIZE);

    if (!len || len >= BUF_SIZE)
    {
        goto fail;
    }

    wchar_t *lastSlash = wcsrchr(modulePath, L'\\');

    if (!lastSlash)
    {
        goto fail;
    }

    *lastSlash = L'\0';

    if (!format(exePath, BUF_SIZE, L"%ls\\v4win.exe", modulePath) ||
        !format(sysPath, BUF_SIZE, L"%ls\\..\\sys", modulePath))
    {
        goto fail;
    }

    DWORD sysLen = GetFullPathNameW(sysPath, BUF_SIZE, resolvedSys, NULL);

    if (!sysLen || sysLen >= BUF_SIZE)
    {
        goto fail;
    }

    if (!append_quoted(commandLine, BUF_SIZE, exePath))
    {
        goto fail;
    }

    const wchar_t *envRoot = _wgetenv(L"V4WIN_ROOT");

    if (envRoot && *envRoot)
    {
        set_guest_root(envRoot);
    }
    else if (exists(resolvedSys))
    {
        set_guest_root(resolvedSys);
    }

    if ((!envRoot || !*envRoot) && exists(resolvedSys) &&
        (!append(commandLine, BUF_SIZE, L" -r ") ||
         !append_quoted(commandLine, BUF_SIZE, resolvedSys)))
    {
        goto fail;
    }

    if (!append(commandLine, BUF_SIZE, L" --host --here"))
    {
        goto fail;
    }

    if (argc == 1 &&
        (!append(commandLine, BUF_SIZE, L" ") ||
         !append_quoted(commandLine, BUF_SIZE, L"/bin/sh")))
    {
        goto fail;
    }

    bool inOptions = true;
    bool isValue = false;

    for (int i = 1; i < argc; i++)
    {
        const wchar_t *arg = argv[i];

        if (inOptions && (isValue || arg[0] == L'-'))
        {
            isValue = !isValue && takes_value(arg);
        }
        else
        {
            inOptions = false;

            if (!transform_argument(arg, transformed, BUF_SIZE))
            {
                fwprintf(stderr, L"v4run: cannot convert argument: %ls\n", arg);
                goto fail;
            }

            arg = transformed;
        }

        if (!append(commandLine, BUF_SIZE, L" ") || !append_quoted(commandLine, BUF_SIZE, arg))
        {
            fwprintf(stderr, L"v4run: command line too long\n");
            goto fail;
        }
    }

    STARTUPINFOW si = { 0 };
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = { 0 };

    SetConsoleCtrlHandler(ignore_interrupt, TRUE);

    if (!CreateProcessW(exePath, commandLine, NULL, NULL,
        TRUE, 0, NULL, NULL, &si,
        &pi))
    {
        fwprintf(stderr, L"v4run: cannot start v4win.exe: error %lu\n", GetLastError());
        goto fail;
    }

    WaitForSingleObject(pi.hProcess, INFINITE);

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    LocalFree(argv);
    return (int)exitCode;

fail:
    LocalFree(argv);
    return 1;
}