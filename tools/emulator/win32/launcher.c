
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>
#include <wctype.h>
#include <stdbool.h>

#define BUF_SIZE 32768

static bool is_drive_path(const wchar_t *s)
{
    return s[0] && s[1] == L':' && ((s[2] == L'\\') || (s[2] == L'/'));
}

static bool starts_with(const wchar_t *s, const wchar_t *prefix)
{
    return wcsncmp(s, prefix, wcslen(prefix)) == 0;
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

static bool to_host_path(const wchar_t *input, wchar_t *output, size_t outputSize)
{
    wchar_t absolute[BUF_SIZE];

    DWORD len = GetFullPathNameW(input, BUF_SIZE, absolute, NULL);

    if (!len || len >= BUF_SIZE)
    {
        return false;
    }

    normalize_slashes(absolute);

    if (absolute[1] == L':')
    {
        wchar_t result[BUF_SIZE];

        if (swprintf_s(result, BUF_SIZE, L"/host/%lc%s", 
            towlower(absolute[0]), absolute + 2) < 0)
        {
            return false;
        }
        return wcscpy_s(output, outputSize, result) == 0;
    }

    if (starts_with(absolute, L"//"))
    {
        wchar_t result[BUF_SIZE];

        if (swprintf_s(result, BUF_SIZE, L"/host/unc%s", absolute + 1) < 0)
        {
            return false;
        }
        return wcscpy_s(output, outputSize, result) == 0;
    }

    return false;
}

static bool transform_argument(const wchar_t *arg, wchar_t *output, size_t outputSize)
{
    if (arg[0] == L'-')
    {
        return wcscpy_s(output, outputSize, arg) == 0;
    }

    if (is_drive_path(arg) || starts_with(arg, L"\\\\") || starts_with(arg, L"//"))
    {
        return to_host_path(arg, output, outputSize);
    }

    if (starts_with(arg, L"./") || starts_with(arg, L".\\"))
    {
        if (wcscpy_s(output, outputSize, arg) != 0)
            return false;

        normalize_slashes(output);
        return true;
    }

    if (starts_with(arg, L"../") || starts_with(arg, L"..\\"))
    {
        if (wcscpy_s(output, outputSize, arg) != 0)
            return false;

        normalize_slashes(output);
        return true;
    }

    if (wcschr(arg, L'\\') || wcschr(arg, L'/') || wcschr(arg, L'.'))
    {
        return to_host_path(arg, output, outputSize);
    }

    return wcscpy_s(output, outputSize, arg) == 0;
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

    wchar_t modulePath[BUF_SIZE];
    wchar_t exeDir[BUF_SIZE];
    wchar_t exePath[BUF_SIZE];
    wchar_t sysPath[BUF_SIZE];
    wchar_t resolvedSys[BUF_SIZE];
    wchar_t commandLine[BUF_SIZE] = L"";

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

    if (wcscpy_s(exeDir, BUF_SIZE, modulePath) != 0)
    {
        goto fail;
    }

    if (swprintf_s(exePath, BUF_SIZE, L"%s\\v4win.exe", exeDir) < 0)
    {
        goto fail;
    }

    if (swprintf_s(sysPath, BUF_SIZE, L"%s\\..\\sys", exeDir) < 0)
    {
        goto fail;
    }

    DWORD sysLen = GetFullPathNameW(sysPath, BUF_SIZE, resolvedSys, NULL);

    if (!sysLen || sysLen >= BUF_SIZE)
    {
        goto fail;
    }

    if (!append_quoted(commandLine, BUF_SIZE, exePath) ||
        !append(commandLine, BUF_SIZE, L" -r ") ||
        !append_quoted(commandLine, BUF_SIZE, resolvedSys) ||
        !append(commandLine, BUF_SIZE, L" --here"))
    {
        goto fail;
    }

    for (int i = 1; i < argc; i++)
    {
        wchar_t transformed[BUF_SIZE];

        if (!transform_argument(argv[i], transformed, BUF_SIZE))
        {
            fwprintf(stderr, L"Failed to transform argument: %ls\n", argv[i]);
            goto fail;
        }

        if (!append(commandLine, BUF_SIZE, L" ") || !append_quoted(commandLine, BUF_SIZE, transformed))
        {
            goto fail;
        }
    }

    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };

    if (!CreateProcessW(exePath, commandLine, NULL, NULL,
        TRUE, 0, NULL, exeDir, &si, 
        &pi))
    {
        fwprintf(stderr, L"Failed to launch v4win. Error: %lu\n", GetLastError());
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
