// Platform.hpp - small OS helpers (UTF-8 paths, files, dialogs). Header only.
// Paths are UTF-8 std::strings everywhere; on Windows they are converted to UTF-16 for the
// system calls, so folders with non-ASCII characters (e.g. Polish letters) work.
#ifndef SMB_PLATFORM_HPP
#define SMB_PLATFORM_HPP

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace platform
{

#ifdef _WIN32
static const char PATH_SEP = '\\';

inline std::wstring widen(const std::string& s)
{
    if (s.empty())
    {
        return std::wstring();
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), NULL, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

inline std::string narrow(const std::wstring& w)
{
    if (w.empty())
    {
        return std::string();
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, NULL, NULL);
    return s;
}
#else
static const char PATH_SEP = '/';
#endif

inline std::string dirName(const std::string& path)
{
    size_t i = path.find_last_of("/\\");
    if (i == std::string::npos)
    {
        return ".";
    }
    return path.substr(0, i);
}

inline std::string baseName(const std::string& path)
{
    size_t i = path.find_last_of("/\\");
    return i == std::string::npos ? path : path.substr(i + 1);
}

inline std::string joinPath(const std::string& dir, const std::string& file)
{
    if (dir.empty())
    {
        return file;
    }
    char last = dir[dir.size() - 1];
    if (last == '/' || last == '\\')
    {
        return dir + file;
    }
    return dir + PATH_SEP + file;
}

inline bool isAbsolute(const std::string& p)
{
    if (p.size() >= 2 && p[1] == ':')
    {
        return true;                       // C:\...
    }
    return !p.empty() && (p[0] == '/' || p[0] == '\\');
}

inline std::string lower(std::string s)
{
    for (size_t i = 0; i < s.size(); i++)
    {
        if (s[i] >= 'A' && s[i] <= 'Z')
        {
            s[i] = (char)(s[i] + 32);
        }
    }
    return s;
}

/** Full path of the running executable. */
inline std::string exePath()
{
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(NULL, buf, MAX_PATH * 4);
    return narrow(std::wstring(buf, n));
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n < 0)
    {
        return std::string();
    }
    buf[n] = 0;
    return std::string(buf);
#endif
}

inline FILE* openFile(const std::string& path, const char* mode)
{
#ifdef _WIN32
    return _wfopen(widen(path).c_str(), widen(mode).c_str());
#else
    return fopen(path.c_str(), mode);
#endif
}

inline bool readFile(const std::string& path, std::vector<uint8_t>& out, size_t maxSize = 64u * 1024u * 1024u)
{
    FILE* f = openFile(path, "rb");
    if (f == NULL)
    {
        return false;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || (size_t)size > maxSize)
    {
        fclose(f);
        return false;
    }
    out.assign((size_t)size, 0);
    size_t got = size > 0 ? fread(&out[0], 1, (size_t)size, f) : 0;
    fclose(f);
    return got == (size_t)size;
}

inline bool writeFile(const std::string& path, const void* data, size_t size)
{
    FILE* f = openFile(path, "wb");
    if (f == NULL)
    {
        return false;
    }
    size_t put = size > 0 ? fwrite(data, 1, size, f) : 0;
    bool ok = (fclose(f) == 0) && put == size;
    return ok;
}

inline bool fileExists(const std::string& path)
{
    FILE* f = openFile(path, "rb");
    if (f == NULL)
    {
        return false;
    }
    fclose(f);
    return true;
}

inline void removeFile(const std::string& path)
{
#ifdef _WIN32
    DeleteFileW(widen(path).c_str());
#else
    unlink(path.c_str());
#endif
}

inline bool makeDir(const std::string& path)
{
#ifdef _WIN32
    return CreateDirectoryW(widen(path).c_str(), NULL) != 0 || GetLastError() == ERROR_ALREADY_EXISTS;
#else
    return mkdir(path.c_str(), 0755) == 0;
#endif
}

/** Per-user data folder for this program (created on demand by the caller). */
inline std::string appDataDir()
{
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH * 2);
    if (n == 0 || n >= MAX_PATH * 2)
    {
        return std::string();
    }
    return joinPath(narrow(std::wstring(buf, n)), "SuperMarioBros");
#else
    const char* home = getenv("HOME");
    return home != NULL ? joinPath(home, ".smbc") : std::string();
#endif
}

/** True if a file can be created in the given folder. */
inline bool canWriteDir(const std::string& dir)
{
    std::string probe = joinPath(dir, ".smbc_write_test");
    FILE* f = openFile(probe, "wb");
    if (f == NULL)
    {
        return false;
    }
    fclose(f);
    removeFile(probe);
    return true;
}

/** Names (not paths) of files in a folder whose lower-case name ends with ext, e.g. ".nes". */
inline std::vector<std::string> listFiles(const std::string& dir, const std::string& ext)
{
    std::vector<std::string> result;
#ifdef _WIN32
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(widen(joinPath(dir, "*")).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
    {
        return result;
    }
    do
    {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            continue;
        }
        std::string name = narrow(fd.cFileName);
        std::string l = lower(name);
        if (l.size() >= ext.size() && l.compare(l.size() - ext.size(), ext.size(), ext) == 0)
        {
            result.push_back(name);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR* d = opendir(dir.c_str());
    if (d == NULL)
    {
        return result;
    }
    while (struct dirent* e = readdir(d))
    {
        std::string name = e->d_name;
        std::string l = lower(name);
        if (l.size() >= ext.size() && l.compare(l.size() - ext.size(), ext.size(), ext) == 0)
        {
            result.push_back(name);
        }
    }
    closedir(d);
#endif
    return result;
}

/** Shows the standard "open file" dialog for a .nes ROM. Returns "" if cancelled. */
inline std::string openRomDialog(const std::string& startDir)
{
#ifdef _WIN32
    static wchar_t file[32768];
    file[0] = 0;
    std::wstring dir = widen(startDir);
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.lpstrFilter = L"NES ROM (*.nes)\0*.nes\0All files (*.*)\0*.*\0\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    ofn.lpstrInitialDir = dir.empty() ? NULL : dir.c_str();
    ofn.lpstrTitle = L"Select your Super Mario Bros. (NES) ROM file";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn))
    {
        return narrow(file);
    }
#else
    (void)startDir;
#endif
    return std::string();
}

/** Shows the standard "save file" dialog for an .exe. Returns "" if cancelled. */
inline std::string saveExeDialog(const std::string& startDir, const std::string& defaultName)
{
#ifdef _WIN32
    static wchar_t file[32768];
    std::wstring name = widen(defaultName);
    wcsncpy(file, name.c_str(), 32767);
    file[32767] = 0;
    std::wstring dir = widen(startDir);
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.lpstrFilter = L"Program (*.exe)\0*.exe\0\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = 32768;
    ofn.lpstrInitialDir = dir.empty() ? NULL : dir.c_str();
    ofn.lpstrDefExt = L"exe";
    ofn.lpstrTitle = L"Save a standalone copy (includes your ROM - keep it private)";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (GetSaveFileNameW(&ofn))
    {
        return narrow(file);
    }
#else
    (void)startDir;
    (void)defaultName;
#endif
    return std::string();
}

} // namespace platform

#endif
