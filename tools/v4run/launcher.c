#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>
#include <wctype.h>
#include <stdbool.h>
#include <stdarg.h>

// @TODO recognize paths inside guest root, and rewrite them (e.g. sys/bin/sh -> /bin/sh)

#define BUF_SIZE 32768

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

static bool to_host_path(const wchar_t *input, wchar_t *output, size_t outputSize)
{
    static wchar_t absolute[BUF_SIZE];

    DWORD len = GetFullPathNameW(input, BUF_SIZE, absolute, NULL);

    if (!len || len >= BUF_SIZE)
    {
        return false;
    }

    normalize_slashes(absolute);

    const wchar_t *path = absolute;

    if (wcsncmp(path, L"//?/", 4) == 0 && path[4] && path[5] == L':')
    {
        path += 4;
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

static bool transform_argument(const wchar_t *arg, wchar_t *output, size_t outputSize)
{
    if (is_drive_path(arg) || is_unc(arg) ||
        (arg[0] == L'\\' && exists(arg)))
    {
        return to_host_path(arg, output, outputSize);
    }

    if (!format(output, outputSize, L"%ls", arg))
    {
        return false;
    }

    if (arg[0] != L'-' && wcschr(arg, L'\\') && names_host_file(arg))
    {
        normalize_slashes(output);
    }

    return true;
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