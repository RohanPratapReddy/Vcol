/* icon.c: vcol icon: files that end with .vcol get the logo of Vcol as their icon, for this user only.
 *
 *   Windows        the registry below HKEY_CURRENT_USER\\Software\\Classes; the icon is the one inside vcol.exe (cmd.ico, cmd.rc)
 *   Linux, BSD     a type of files and its picture below $XDG_DATA_HOME or ~/.local/share (shared-mime-info, hicolor). Vcol starts no other program, so it only says how the desktop reads them again
 *                  app: also what opens them, below Software\\Classes, and a link in the start menu
 *                  app on Linux: also applications/vcol.desktop, which the start menu and the file manager read
 *   macOS          only an app can bring a type of files with an icon: refused
 *
 * Nothing happens by itself: only this command writes, and "off" takes away only what it wrote. The terms of the logo: packaging/logo/LICENSE */

#ifdef _WIN32
#include <shlobj.h>
static const wchar_t c_ik_ext[] = L"Software\\Classes\\.vcol", c_ik_type[] = L"Software\\Classes\\Vcol.File", c_ik_icon[] = L"Software\\Classes\\Vcol.File\\DefaultIcon", c_ik_name[] = L"Vcol.File";
static int c_ireg(LSTATUS r) { return r == ERROR_SUCCESS ? CX_OK : c_say(r == ERROR_ACCESS_DENIED ? VU_E_PERM : VU_E_IO, "the registry of Windows: error %lu", (unsigned long)r); }
static LSTATUS c_iread(const wchar_t *key, wchar_t *out, DWORD chars) {                 /* the unnamed value; "" when there is none */
    DWORD n = (DWORD)(chars * sizeof *out);
    out[0] = 0;
    LSTATUS r = RegGetValueW(HKEY_CURRENT_USER, key, NULL, RRF_RT_REG_SZ, NULL, out, &n);
    if (r != ERROR_SUCCESS) out[0] = 0;
    return r == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : r;
}
static LSTATUS c_iwrite(const wchar_t *key, const wchar_t *value) { return RegSetKeyValueW(HKEY_CURRENT_USER, key, NULL, REG_SZ, value, (DWORD)((wcslen(value) + 1) * sizeof *value)); }
static int c_icon_path(wchar_t *out, size_t chars) {                                    /* "C:\\..\\vcol.exe",0 */
    wchar_t p[4096];
    const DWORD n = GetModuleFileNameW(NULL, p, 4096);
    if (!n || n >= 4096 || n + 8 > chars) return c_say(VU_E_OTHER, "the path of this program is not known, or it is too long");
    swprintf(out, chars, L"\"%ls\",0", p);
    return CX_OK;
}
/* ---- app: what opens the files, and the link in the start menu */
static const wchar_t c_ik_open[] = L"Software\\Classes\\Vcol.File\\shell\\open\\command", c_ik_qext[] = L"Software\\Classes\\.qvcol", c_ik_qtype[] = L"Software\\Classes\\Vcol.Programs",
    c_ik_qicon[] = L"Software\\Classes\\Vcol.Programs\\DefaultIcon", c_ik_qopen[] = L"Software\\Classes\\Vcol.Programs\\shell\\open\\command", c_ik_qname[] = L"Vcol.Programs";
static int c_icon_command(wchar_t *out, size_t chars) {               /* "C:\\..\\vcol.exe" app --browser "%1" */
    wchar_t p[4096];
    if (!c_desk_path(p, 4096) && wcslen(p) + 30 < chars) { swprintf(out, chars, L"\"%ls\" \"%%1\"", p); return CX_OK; }      /* the desktop program */
    const DWORD n = GetModuleFileNameW(NULL, p, 4096);
    if (!n || n >= 4096 || n + 30 > chars) return c_say(VU_E_OTHER, "the path of this program is not known, or it is too long");
    swprintf(out, chars, L"\"%ls\" app --browser \"%%1\"", p);
    return CX_OK;
}
static int c_icon_link(int on) {                                       /* Vcol.lnk in the start menu of this user. ole32 is loaded only here */
    typedef HRESULT (WINAPI *Init)(void *, DWORD); typedef void (WINAPI *Uninit)(void); typedef HRESULT (WINAPI *Make)(REFCLSID, IUnknown *, DWORD, REFIID, void **);
    static const GUID link = {0x00021401, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}}, face = {0x000214F9, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}}, file = {0x0000010B, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
    wchar_t at[MAX_PATH + 20], me[4096], home[MAX_PATH];
    if (SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, at)) return c_say(VU_E_NOTFOUND, "the start menu of this user was not found");
    wcscat(at, L"\\Vcol.lnk");
    if (!on) return DeleteFileW(at) || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? CX_OK : c_say(VU_E_IO, "the link in the start menu could not be taken away");
    const int desk = !c_desk_path(me, 4096); const DWORD n = desk ? 1 : GetModuleFileNameW(NULL, me, 4096); HMODULE m = LoadLibraryExW(L"ole32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32); int ok = 0;
    if (n && n < 4096 && m) {
        Init init = (Init)(void *)GetProcAddress(m, "CoInitializeEx"); Uninit uninit = (Uninit)(void *)GetProcAddress(m, "CoUninitialize"); Make make = (Make)(void *)GetProcAddress(m, "CoCreateInstance");
        IShellLinkW *l = NULL; IPersistFile *f = NULL;
        if (init && uninit && make && init(NULL, COINIT_APARTMENTTHREADED) >= 0) {
            if (make(&link, NULL, CLSCTX_INPROC_SERVER, &face, (void **)&l) >= 0) {
                ok = l->lpVtbl->SetPath(l, me) >= 0 && l->lpVtbl->SetArguments(l, desk ? L"" : L"app --browser") >= 0 && l->lpVtbl->SetIconLocation(l, me, 0) >= 0 && l->lpVtbl->SetShowCmd(l, desk ? SW_SHOWNORMAL : SW_SHOWMINNOACTIVE) >= 0;
                if (ok && !SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, home)) (void)l->lpVtbl->SetWorkingDirectory(l, home);
                if (ok && (ok = l->lpVtbl->QueryInterface(l, &file, (void **)&f) >= 0)) { ok = f->lpVtbl->Save(f, at, TRUE) >= 0; f->lpVtbl->Release(f); }
                l->lpVtbl->Release(l);
            }
            uninit();
        }
    }
    if (m) FreeLibrary(m);
    return ok ? CX_OK : c_say(VU_E_IO, "the link in the start menu could not be made");
}
static int c_icon_app_is(int *on) {
    wchar_t want[4200], has[4200]; int rc = c_icon_command(want, 4200); LSTATUS r = ERROR_SUCCESS;
    if (!rc) r = c_iread(c_ik_open, has, 4200);
    if (!rc && !(rc = c_ireg(r))) *on = !_wcsicmp(has, want);
    return rc;
}
static int c_icon_on(void);
static int c_icon_app(void) {
    wchar_t open[4200], icon[4200], type[300]; int rc = c_icon_command(open, 4200); if (!rc) rc = c_icon_path(icon, 4200);
    if (rc || (rc = c_ireg(c_iread(c_ik_qext, type, 300)))) return rc;
    if (type[0] && _wcsicmp(type, c_ik_qname)) return c_say(VU_E_EXISTS, "another program has files that end with .qvcol (%ls): nothing was changed", type);
    if ((rc = c_icon_on())) return rc;
    LSTATUS r = c_iwrite(c_ik_open, open);
    if (r == ERROR_SUCCESS) r = c_iwrite(c_ik_qtype, L"Programs of a Vcol file");
    if (r == ERROR_SUCCESS) r = c_iwrite(c_ik_qicon, icon);
    if (r == ERROR_SUCCESS) r = c_iwrite(c_ik_qopen, open);
    if (r == ERROR_SUCCESS) r = c_iwrite(c_ik_qext, c_ik_qname);
    if ((rc = c_ireg(r)) || (rc = c_icon_link(1))) return rc;
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    c_note(".vcol and .qvcol files open with Vcol now, and Vcol stands in the start menu");
    return CX_OK;
}
static int c_icon_app_off(void) {
    wchar_t type[300]; int rc = c_ireg(c_iread(c_ik_qext, type, 300)); LSTATUS r = ERROR_SUCCESS; if (rc) return rc;
    if (!_wcsicmp(type, c_ik_qname)) r = RegDeleteKeyValueW(HKEY_CURRENT_USER, c_ik_qext, NULL);
    if (r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND) r = RegDeleteTreeW(HKEY_CURRENT_USER, c_ik_qtype);
    if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    return (rc = c_ireg(r)) ? rc : c_icon_link(0);
}
static int c_icon_state(int *on) {
    wchar_t want[4200], has[4200], type[300];
    int rc = c_icon_path(want, 4200);
    LSTATUS r = ERROR_SUCCESS;
    if (!rc && (r = c_iread(c_ik_ext, type, 300)) == ERROR_SUCCESS) r = c_iread(c_ik_icon, has, 4200);
    if (!rc && !(rc = c_ireg(r))) *on = !_wcsicmp(type, c_ik_name) && !_wcsicmp(has, want);
    return rc;
}
static int c_icon_on(void) {
    wchar_t want[4200], type[300];
    int rc = c_icon_path(want, 4200);
    if (rc || (rc = c_ireg(c_iread(c_ik_ext, type, 300)))) return rc;
    if (type[0] && _wcsicmp(type, c_ik_name)) return c_say(VU_E_EXISTS, "another program has files that end with .vcol (%ls): nothing was changed", type);
    LSTATUS r = c_iwrite(c_ik_type, L"Vcol file");
    if (r == ERROR_SUCCESS) r = c_iwrite(c_ik_icon, want);
    if (r == ERROR_SUCCESS) r = c_iwrite(c_ik_ext, c_ik_name);
    if ((rc = c_ireg(r))) return rc;
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    c_note("files that end with .vcol have the logo of Vcol now. It is inside this program: after moving vcol.exe, vcol icon on once more");
    return CX_OK;
}
static int c_icon_off(void) {
    wchar_t type[300];
    int rc = c_ireg(c_iread(c_ik_ext, type, 300));
    if (rc) return rc;
    LSTATUS r = ERROR_SUCCESS;
    if (!_wcsicmp(type, c_ik_name)) r = RegDeleteKeyValueW(HKEY_CURRENT_USER, c_ik_ext, NULL);      /* the key may hold what others wrote */
    if (r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND) r = RegDeleteTreeW(HKEY_CURRENT_USER, c_ik_type);
    if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    if ((rc = c_ireg(r))) return rc;
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    return CX_OK;
}
#elif defined(__APPLE__)
static int c_icon_no(void) { return c_say(VU_E_UNSUPPORTED, "on macOS only an app can give files an icon, not a program of the terminal"); }
static int c_icon_state(int *on) { *on = 0; return CX_OK; }
static int c_icon_on(void) { return c_icon_no(); }
static int c_icon_off(void) { return c_icon_no(); }
static int c_icon_app_is(int *on) { *on = 0; return CX_OK; }
static int c_icon_app(void) { return c_icon_no(); }
static int c_icon_app_off(void) { return CX_OK; }
#else
/* packaging/logo/vcol.svg, byte for byte (tests/cli.py compares them) */
static const char c_logo[] =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64' width='64' height='64'><title>Vcol</title><path fill='none' stroke='#F28C28' stroke-opacity='0.2' "
    "stroke-width='0.2' d='M16.53 59.07L16.29 58.93M47.47 59.07L47.71 58.93M0.82 32.25L0.82 31.75M63.18 32.25L63.18 31.75M26.78 62.74L7.99 51.89M37.22 62.74L56.01 51.89M2.77 "
    "42.85L2.77 21.15M61.23 42.85L61.23 21.15M31.43 63.17L5.29 48.08M32.57 63.17L58.71 48.08M4.72 47.1L4.72 16.9M59.28 47.1L59.28 16.9M35.07 63.03L6.67 46.63M28.93 "
    "63.03L57.33 46.63M6.67 46.63L6.67 13.82M57.33 46.63L57.33 13.82M38.17 62.56L8.62 45.5M25.83 62.56L55.38 45.5M8.62 45.5L8.62 11.38M55.38 45.5L55.38 11.38M40.89 "
    "61.88L10.57 44.38M23.11 61.88L53.43 44.38M10.57 44.38L10.57 9.36M53.43 44.38L53.43 9.36M43.33 61.04L12.52 43.25M20.67 61.04L51.48 43.25M12.52 43.25L12.52 7.66M51.48 "
    "43.25L51.48 7.66M45.55 60.08L14.46 42.13M18.45 60.08L49.54 42.13M14.46 42.13L14.46 6.22M49.54 42.13L49.54 6.22M47.59 59L16.41 41M16.41 59L47.59 41M16.41 41L16.41 5M47.59 "
    "41L47.59 5M49.46 57.83L18.36 39.88M14.54 57.83L45.64 39.88M18.36 39.88L18.36 3.96M45.64 39.88L45.64 3.96M51.18 56.58L20.31 38.75M12.82 56.58L43.69 38.75M20.31 "
    "38.75L20.31 3.1M43.69 38.75L43.69 3.1M52.78 55.25L22.26 37.63M11.22 55.25L41.74 37.63M22.26 37.63L22.26 2.38M41.74 37.63L41.74 2.38M54.25 53.84L24.21 36.5M9.75 "
    "53.84L39.79 36.5M24.21 36.5L24.21 15.79M24.21 7.61L24.21 1.81M39.79 36.5L39.79 15.79M39.79 7.61L39.79 1.81M55.6 52.37L26.15 35.38M8.4 52.37L37.85 35.38M26.15 35.38L26.15 "
    "18.28M26.15 5.12L26.15 1.38M37.85 35.38L37.85 18.28M37.85 5.12L37.85 1.38M56.84 50.84L28.1 34.25M7.16 50.84L35.9 34.25M28.1 34.25L28.1 19.59M28.1 3.81L28.1 1.07M35.9 "
    "34.25L35.9 19.59M35.9 3.81L35.9 1.07M57.97 49.25L30.05 33.13M6.03 49.25L33.95 33.13M30.05 33.13L30.05 20.28M30.05 3.12L30.05 0.88M33.95 33.13L33.95 20.28M33.95 "
    "3.12L33.95 0.88M59 47.59L32 32M5 47.59L32 32M32 32L32 20.5M32 2.9L32 0.82M32 32L32 20.5M32 2.9L32 0.82M4.08 45.87L32 29.75M59.92 45.87L32 29.75M3.26 44.09L32 27.5M60.74 "
    "44.09L32 27.5M2.56 42.25L32 25.25M61.44 42.25L32 25.25M1.96 40.34L32 23M62.04 40.34L32 23M1.48 38.37L32 20.75M62.52 38.37L32 20.75M1.12 36.33L29.28 20.07M62.88 "
    "36.33L34.72 20.07M0.9 34.21L27.16 19.05M63.1 34.21L36.84 19.05M0.82 32L25.57 17.71M63.18 32L38.43 17.71M0.91 29.7L24.4 16.14M63.09 29.7L39.6 16.14M1.18 27.29L23.61 "
    "14.35M62.82 27.29L40.39 14.35M1.68 24.76L23.22 12.32M62.32 24.76L40.78 12.32M2.45 22.06L23.37 9.98M61.55 22.06L40.63 9.98M3.59 19.15L24.52 7.07M31.73 2.9L32 2.75M60.41 "
    "19.15L39.48 7.07M32.27 2.9L32 2.75M5.29 15.92L31.43 0.83M58.71 15.92L32.57 0.83M7.99 12.11L26.78 1.26M56.01 12.11L37.22 1.26M16.29 5.07L16.53 4.93M47.71 5.07L47.47 "
    "4.93'/><path fill='none' stroke='#F28C28' stroke-opacity='0.42' stroke-width='0.34' d='M16.53 59.07L16.29 58.93M47.47 59.07L47.71 58.93M0.82 32.25L0.82 31.75M63.18 "
    "32.25L63.18 31.75M38.17 62.56L8.62 45.5M25.83 62.56L55.38 45.5M8.62 45.5L8.62 11.38M55.38 45.5L55.38 11.38M47.59 59L16.41 41M16.41 59L47.59 41M16.41 41L16.41 5M47.59 "
    "41L47.59 5M54.25 53.84L24.21 36.5M9.75 53.84L39.79 36.5M24.21 36.5L24.21 15.79M24.21 7.61L24.21 1.81M39.79 36.5L39.79 15.79M39.79 7.61L39.79 1.81M59 47.59L32 32M5 "
    "47.59L32 32M32 32L32 20.5M32 2.9L32 0.82M32 32L32 20.5M32 2.9L32 0.82M1.96 40.34L32 23M62.04 40.34L32 23M0.82 32L25.57 17.71M63.18 32L38.43 17.71M2.45 22.06L23.37 "
    "9.98M61.55 22.06L40.63 9.98M16.29 5.07L16.53 4.93M47.71 5.07L47.47 4.93'/><g fill='none' stroke='#D91A7A' stroke-opacity='1' stroke-width='0.56' stroke-linecap='round' "
    "stroke-linejoin='round'><path d='M28.72 10.73L29.73 8.22L30.65 9.77zM25.9 14.29C26.34 13.12 26.82 12.84 27.26 13.5C27.7 14.17 28.19 13.89 28.63 12.72M29.86 11.39L30.7 "
    "11.73L29.99 13.1L29.16 12.77z'/></g><circle cx='32' cy='11.7' r='8.8' fill='none' stroke='#D91A7A' stroke-width='0.7'/><path fill='#D91A7A' fill-opacity='1' d='M25.9 "
    "11.45C25.9 10.88 26.29 10.2 26.78 9.92C27.27 9.64 27.66 9.87 27.66 10.43C27.66 10.99 27.27 11.67 26.78 11.95C26.29 12.23 25.9 12.01 25.9 11.45zM27.84 11.95C27.84 11.76 "
    "27.97 11.52 28.14 11.42C28.31 11.32 28.45 11.4 28.45 11.6C28.45 11.79 28.31 12.03 28.14 12.13C27.97 12.23 27.84 12.15 27.84 11.95zM26.47 15.39C26.47 15.19 26.61 14.95 "
    "26.78 14.85C26.95 14.75 27.09 14.83 27.09 15.03C27.09 15.23 26.95 15.47 26.78 15.56C26.61 15.66 26.47 15.58 26.47 15.39zM28.23 14.57C28.23 14.38 28.37 14.14 28.54 "
    "14.04C28.71 13.94 28.85 14.02 28.85 14.22C28.85 14.41 28.71 14.65 28.54 14.75C28.37 14.85 28.23 14.77 28.23 14.57zM27.92 9.46C27.92 9.27 28.06 9.03 28.23 8.93C28.4 8.83 "
    "28.54 8.91 28.54 9.11C28.54 9.3 28.4 9.54 28.23 9.64C28.06 9.74 27.92 9.66 27.92 9.46z'/><path fill='#D91A7A' fill-opacity='1' d='M33.08 7.13L34.4 7.89L34.4 9.41L33.08 "
    "8.65zM33.08 9.41L34.4 10.18L34.4 11.7L33.08 10.94zM33.08 11.7L34.4 12.46L34.4 13.99L33.08 13.22zM35.06 8.27L36.38 9.03L36.38 10.56L35.06 9.79zM35.06 10.56L36.38 "
    "11.32L36.38 12.84L35.06 12.08zM35.06 12.84L36.38 13.61L36.38 15.13L35.06 14.37zM37.04 9.41L38.37 10.17L38.37 11.7L37.04 10.94zM37.04 11.7L38.37 12.46L38.37 13.99L37.04 "
    "13.23zM37.04 13.99L38.37 14.75L38.37 16.27L37.04 15.51z'/><path fill='#101418' fill-opacity='.18' d='M15.72 52.5L24.38 47.5L15.72 42.5L7.06 47.5z'/><path fill='#101418' "
    "fill-opacity='.18' d='M48.28 52.5L56.94 47.5L48.28 42.5L39.62 47.5z'/><path fill='#101418' fill-opacity='.18' d='M23.86 57.2L32.52 52.2L23.86 47.2L15.2 52.2z'/><path "
    "fill='#101418' fill-opacity='.18' d='M40.14 57.2L48.8 52.2L40.14 47.2L31.48 52.2z'/><path fill='#101418' fill-opacity='.18' d='M32 61.9L40.66 56.9L32 51.9L23.34 56.9z'/>"
    "<path fill='#095660' d='M15.72 51.6L8.62 47.5L8.62 18.5L15.72 22.6z'/><path fill='#0E7C86' d='M15.72 51.6L22.82 47.5L22.82 18.5L15.72 22.6z'/><path fill='#7FD6D0' "
    "d='M15.72 22.6L22.82 18.5L15.72 14.4L8.62 18.5z'/><path fill='none' stroke='#fff' stroke-opacity='0.35' stroke-width='0.3' d='M15.72 51.6L15.72 22.6M8.62 18.5L15.72 "
    "22.6M15.72 22.6L22.82 18.5M8.62 37.83L15.72 41.93M15.72 41.93L22.82 37.83M8.62 28.17L15.72 32.27M15.72 32.27L22.82 28.17'/><path fill='none' stroke='#095660' "
    "stroke-width='0.59' stroke-linecap='round' stroke-linejoin='round' d='M15.34 16.01L20.03 18.72L16.09 20.99L11.4 18.28zM14.03 16.77L18.72 19.48M12.72 17.52L17.41 "
    "20.23M15.72 17.74L13.09 19.26'/><path fill='none' stroke='#fff' stroke-width='0.63' stroke-linecap='round' stroke-linejoin='round' d='M9.68 21.81L14.66 24.68L14.66 "
    "28.96L9.68 26.08zM9.93 25.96L11.42 24.95L12.52 26.76L13.26 26.55L14.51 28.66'/><path fill='#fff' d='M12.92 24.96C12.92 24.69 13.12 24.59 13.36 24.74C13.61 24.88 13.81 "
    "25.21 13.81 25.48C13.81 25.74 13.61 25.84 13.36 25.7C13.12 25.56 12.92 25.22 12.92 24.96z'/><path fill='none' stroke='#fff' stroke-width='0.63' stroke-linecap='round' "
    "stroke-linejoin='round' d='M9.68 41.14L14.66 44.02L14.66 48.29L9.68 45.42zM11.57 43.41L11.57 45.33L13.11 45.26z'/><path fill='#095660' d='M48.28 51.6L41.18 47.5L41.18 "
    "18.5L48.28 22.6z'/><path fill='#0E7C86' d='M48.28 51.6L55.38 47.5L55.38 18.5L48.28 22.6z'/><path fill='#7FD6D0' d='M48.28 22.6L55.38 18.5L48.28 14.4L41.18 18.5z'/><path "
    "fill='none' stroke='#fff' stroke-opacity='0.35' stroke-width='0.3' d='M48.28 51.6L48.28 22.6M41.18 18.5L48.28 22.6M48.28 22.6L55.38 18.5M41.18 37.83L48.28 41.93M48.28 "
    "41.93L55.38 37.83M41.18 28.17L48.28 32.27M48.28 32.27L55.38 28.17'/><path fill='none' stroke='#095660' stroke-width='0.59' stroke-linecap='round' stroke-linejoin='round' "
    "d='M47.91 20.99L44.06 18.77L45.84 17.74L47.34 17.8L49.55 16.52L52.6 18.28zM45.79 19.77L50.49 17.06'/><path fill='none' stroke='#fff' stroke-width='0.63' "
    "stroke-linecap='round' stroke-linejoin='round' d='M51.83 23.24L51.83 25.12M49.84 28.4L49.84 26.27L53.82 23.97L53.82 26.1M51.83 25.12L51.83 27.25'/><path fill='#fff' "
    "d='M51.13 23.43C51.13 23.02 51.45 22.5 51.83 22.28C52.22 22.06 52.53 22.21 52.53 22.63C52.53 23.04 52.22 23.56 51.83 23.78C51.45 24 51.13 23.85 51.13 23.43zM49.14 "
    "29.07C49.14 28.66 49.45 28.15 49.84 27.92C50.22 27.7 50.54 27.86 50.54 28.27C50.54 28.68 50.22 29.2 49.84 29.42C49.45 29.64 49.14 29.49 49.14 29.07zM51.13 27.92C51.13 "
    "27.51 51.45 27 51.83 26.77C52.22 26.55 52.53 26.71 52.53 27.12C52.53 27.53 52.22 28.05 51.83 28.27C51.45 28.49 51.13 28.34 51.13 27.92zM53.13 26.77C53.13 26.36 53.44 "
    "25.85 53.82 25.62C54.21 25.4 54.52 25.56 54.52 25.97C54.52 26.38 54.21 26.9 53.82 27.12C53.44 27.34 53.13 27.19 53.13 26.77z'/><path fill='none' stroke='#fff' "
    "stroke-width='0.63' stroke-linecap='round' stroke-linejoin='round' d='M51.43 45.37L51.43 43.02C50.22 43.72 49.24 45.34 49.24 46.64C49.24 47.94 50.22 48.43 51.43 "
    "47.73C52.64 47.03 53.62 45.41 53.62 44.11zM52.53 43.57L52.53 41.53C53.57 40.93 54.42 41.35 54.42 42.47z'/><path fill='#0E4680' d='M23.86 56.3L16.76 52.2L16.76 23.2L23.86 "
    "27.3z'/><path fill='#1666B8' d='M23.86 56.3L30.96 52.2L30.96 23.2L23.86 27.3z'/><path fill='#86BDF2' d='M23.86 27.3L30.96 23.2L23.86 19.1L16.76 23.2z'/><path fill='none' "
    "stroke='#fff' stroke-opacity='0.35' stroke-width='0.3' d='M23.86 56.3L23.86 27.3M16.76 23.2L23.86 27.3M23.86 27.3L30.96 23.2M16.76 42.53L23.86 46.63M23.86 46.63L30.96 "
    "42.53M16.76 32.87L23.86 36.97M23.86 36.97L30.96 32.87'/><path fill='none' stroke='#0E4680' stroke-width='0.59' stroke-linecap='round' stroke-linejoin='round' d='M23.25 "
    "21.11C24.33 20.49 28.55 22.93 27.47 23.55C26.39 24.17 22.17 21.74 23.25 21.11L20.25 22.85C19.17 23.47 23.39 25.91 24.47 25.29L27.47 23.55M21.75 21.98C20.67 22.6 24.89 "
    "25.04 25.97 24.42'/><path fill='none' stroke='#fff' stroke-width='0.63' stroke-linecap='round' stroke-linejoin='round' d='M17.82 37.78L17.82 38.85M19.06 37.43L19.06 "
    "40.64M20.31 37.08L20.31 42.42M21.55 39.13L21.55 41.81M22.8 40.65L22.8 41.72'/><path fill='#0E4680' d='M40.14 56.3L33.04 52.2L33.04 23.2L40.14 27.3z'/><path "
    "fill='#1666B8' d='M40.14 56.3L47.24 52.2L47.24 23.2L40.14 27.3z'/><path fill='#86BDF2' d='M40.14 27.3L47.24 23.2L40.14 19.1L33.04 23.2z'/><path fill='none' stroke='#fff' "
    "stroke-opacity='0.35' stroke-width='0.3' d='M40.14 56.3L40.14 27.3M33.04 23.2L40.14 27.3M40.14 27.3L47.24 23.2M33.04 42.53L40.14 46.63M40.14 46.63L47.24 42.53M33.04 "
    "32.87L40.14 36.97M40.14 36.97L47.24 32.87'/><path fill='none' stroke='#0E4680' stroke-width='0.59' stroke-linecap='round' stroke-linejoin='round' d='M38.08 24.39C36.83 "
    "23.67 36.83 22.51 38.08 21.79C39.32 21.07 41.34 21.07 42.58 21.79C43.82 22.51 43.82 23.67 42.58 24.39C41.88 24.8 40.94 24.96 40.05 24.93M37.04 24.39L38.08 23.8L38.31 "
    "24.53zM39.16 22.41L40.42 23.15L41.92 22.93'/><path fill='none' stroke='#fff' stroke-width='0.63' stroke-linecap='round' stroke-linejoin='round' d='M41.45 43.45L45.93 "
    "36.05M43.44 37.49L45.93 36.05L45.93 38.72'/><path fill='#3E2A80' d='M32 61L24.9 56.9L24.9 27.9L32 32z'/><path fill='#5B3FB5' d='M32 61L39.1 56.9L39.1 27.9L32 32z'/><path "
    "fill='#B7A3F0' d='M32 32L39.1 27.9L32 23.8L24.9 27.9z'/><path fill='none' stroke='#fff' stroke-opacity='0.35' stroke-width='0.3' d='M32 61L32 32M24.9 27.9L32 32M32 "
    "32L39.1 27.9M24.9 47.23L32 51.33M32 51.33L39.1 47.23M24.9 37.57L32 41.67M32 41.67L39.1 37.57'/><path fill='none' stroke='#3E2A80' stroke-width='0.59' "
    "stroke-linecap='round' stroke-linejoin='round' d='M27.78 28.17L32.47 25.46L33.69 26.17L29 28.88zM29.37 28.66L32.14 30.26L36.08 27.98L33.31 26.38M31.81 28.55L33.13 "
    "27.79'/><path fill='none' stroke='#fff' stroke-width='0.63' stroke-linecap='round' stroke-linejoin='round' d='M27.45 31.53C26.21 30.82 27.2 33.74 26.06 33.4C27.2 34.39 "
    "26.21 36.16 27.45 36.88M29.45 32.68C30.69 33.4 29.69 35.18 30.84 36.16C29.69 35.82 30.69 38.75 29.45 38.03'/><path fill='#fff' d='M28 33.46C28 33.19 28.2 33.09 28.45 "
    "33.23C28.7 33.38 28.9 33.71 28.9 33.97C28.9 34.24 28.7 34.34 28.45 34.2C28.2 34.05 28 33.72 28 33.46zM28 35.59C28 35.33 28.2 35.23 28.45 35.37C28.7 35.51 28.9 35.85 28.9 "
    "36.11C28.9 36.38 28.7 36.48 28.45 36.33C28.2 36.19 28 35.86 28 35.59z'/><path fill='none' stroke='#fff' stroke-width='0.63' stroke-linecap='round' "
    "stroke-linejoin='round' d='M26.46 51.36L30.44 53.13M26.46 51.36L27.95 55.97M30.44 53.13L27.95 55.97M30.44 53.13L30.94 56.62M27.95 55.97L30.94 56.62'/><path fill='#fff' "
    "d='M25.76 50.96C25.76 50.55 26.07 50.39 26.46 50.61C26.84 50.84 27.15 51.35 27.15 51.76C27.15 52.18 26.84 52.33 26.46 52.11C26.07 51.89 25.76 51.37 25.76 50.96zM29.74 "
    "52.73C29.74 52.31 30.06 52.16 30.44 52.38C30.83 52.6 31.14 53.12 31.14 53.53C31.14 53.94 30.83 54.1 30.44 53.88C30.06 53.65 29.74 53.14 29.74 52.73zM27.25 55.57C27.25 "
    "55.15 27.57 55 27.95 55.22C28.34 55.44 28.65 55.96 28.65 56.37C28.65 56.78 28.34 56.94 27.95 56.72C27.57 56.49 27.25 55.98 27.25 55.57zM30.24 56.22C30.24 55.81 30.55 "
    "55.65 30.94 55.88C31.32 56.1 31.64 56.61 31.64 57.03C31.64 57.44 31.32 57.59 30.94 57.37C30.55 57.15 30.24 56.63 30.24 56.22z'/><path fill='none' stroke='#fff' "
    "stroke-width='0.63' stroke-linecap='round' stroke-linejoin='round' d='M34.06 32.97L33.06 33.55L33.06 38.89L34.06 38.32M37.04 31.25L38.04 30.67L38.04 36.02L37.04 36.59'/>"
    "<path fill='#fff' d='M34.21 34.49C34.21 34.19 34.43 33.83 34.7 33.67C34.98 33.51 35.2 33.62 35.2 33.92C35.2 34.21 34.98 34.58 34.7 34.74C34.43 34.9 34.21 34.79 34.21 "
    "34.49zM35.9 33.51C35.9 33.22 36.12 32.85 36.4 32.69C36.67 32.53 36.9 32.64 36.9 32.94C36.9 33.23 36.67 33.6 36.4 33.76C36.12 33.92 35.9 33.81 35.9 33.51zM34.21 "
    "36.63C34.21 36.33 34.43 35.97 34.7 35.81C34.98 35.65 35.2 35.76 35.2 36.05C35.2 36.35 34.98 36.72 34.7 36.88C34.43 37.04 34.21 36.92 34.21 36.63zM35.9 35.65C35.9 35.36 "
    "36.12 34.99 36.4 34.83C36.67 34.67 36.9 34.78 36.9 35.08C36.9 35.37 36.67 35.74 36.4 35.9C36.12 36.06 35.9 35.95 35.9 35.65z'/><path fill='none' stroke='#fff' "
    "stroke-width='0.63' stroke-linecap='round' stroke-linejoin='round' d='M35.55 51.34L37.94 51.35L37.94 54.13L35.55 56.9L33.16 56.89L33.16 54.11zM33.16 54.11L35.55 "
    "54.12L37.94 51.35M35.55 54.12L35.55 56.9'/><circle cx='32' cy='32' r='31.18' fill='none' stroke='#F28C28' stroke-width='1.5'/></svg>\n";
static const char c_itype[] = "<?xml version='1.0' encoding='UTF-8'?>\n<mime-info xmlns='http://www.freedesktop.org/standards/shared-mime-info'>\n  <mime-type type='application/x-vcol'>\n"
    "    <comment>Vcol file</comment>\n    <icon name='application-x-vcol'/>\n    <glob pattern='*.vcol'/>\n  </mime-type>\n</mime-info>\n";
static const struct { const char *dir, *name, *text; size_t n; } c_ifiles[] = {{"icons/hicolor/scalable/mimetypes", "application-x-vcol.svg", c_logo, sizeof c_logo - 1}, {"mime/packages", "vcol.xml", c_itype, sizeof c_itype - 1}};
#define C_IFILES (sizeof c_ifiles / sizeof *c_ifiles)
static char *c_icon_dir(const char *inside, const char *name) {                          /* NULL: no home */
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    WJBuf b = {NULL, 0, 0};
    if (x && x[0] == '/') c_put(&b, x); else if (h && h[0] == '/') { c_put(&b, h); c_put(&b, "/.local/share"); } else { free(b.p); return NULL; }
    if (inside) { c_put(&b, "/"); c_put(&b, inside); }
    if (name) { c_put(&b, "/"); c_put(&b, name); }
    char *s = c_dup((const char *)b.p, b.n);
    free(b.p);
    return s;
}
static int c_icon_home(void) { return c_say(VU_E_NOTFOUND, "no folder is known for this: HOME is not set"); }
static int c_icon_state(int *on) {
    *on = 1;
    for (size_t k = 0; k < C_IFILES; k++) {
        char *p = c_icon_dir(c_ifiles[k].dir, c_ifiles[k].name), have[sizeof c_logo + 1];
        if (!p) return c_icon_home();
        FILE *f = fopen(p, "rb");
        size_t n = f ? fread(have, 1, sizeof have, f) : 0;
        if (f) fclose(f);
        if (n != c_ifiles[k].n || memcmp(have, c_ifiles[k].text, n)) *on = 0;
        free(p);
    }
    return CX_OK;
}
static void c_icon_again(void) {
    char *d = c_icon_dir(NULL, NULL);
    if (d) c_note("the desktop sees it after this, or after the next login:\n  update-mime-database '%s/mime'; gtk-update-icon-cache -f -t '%s/icons/hicolor'", d, d);
    free(d);
}
static int c_icon_on(void) {
    int rc = CX_OK;
    for (size_t k = 0; !rc && k < C_IFILES; k++) {
        char *d = c_icon_dir(c_ifiles[k].dir, NULL), *p = c_icon_dir(c_ifiles[k].dir, c_ifiles[k].name), err[600];
        if (!d || !p) rc = c_icon_home();
        else {
            int r = vu_mkdirs(d, err, sizeof err);
            if (r) rc = c_say(r, "%s", err);
            else {
                FILE *f = fopen(p, "wb");
                int bad = !f || fwrite(c_ifiles[k].text, 1, c_ifiles[k].n, f) != c_ifiles[k].n;
                if (f && fclose(f)) bad = 1;
                if (bad) rc = c_say(errno == EACCES || errno == EPERM ? VU_E_PERM : VU_E_IO, "%s: %s", p, strerror(errno));
            }
        }
        free(d); free(p);
    }
    if (!rc) c_icon_again();
    return rc;
}
/* ---- app: the .qvcol files, and what opens both */
static const char c_iprog[] = "<?xml version='1.0' encoding='UTF-8'?>\n<mime-info xmlns='http://www.freedesktop.org/standards/shared-mime-info'>\n  <mime-type type='application/x-vcol-programs'>\n"
    "    <comment>Programs of a Vcol file</comment>\n    <icon name='application-x-vcol'/>\n    <glob pattern='*.qvcol'/>\n  </mime-type>\n</mime-info>\n";
static const char *const c_iapp[2][2] = {{"mime/packages", "vcol-app.xml"}, {"applications", "vcol.desktop"}};
static int c_icon_text(int k, char **out) {                           /* what stands in this one. *out: NULL when the path of this program cannot stand there */
    char me[4096] = ""; *out = NULL;
    if (!k) { *out = c_dup(c_iprog, sizeof c_iprog - 1); return CX_OK; }
#if defined(__linux__)
    const ssize_t n = readlink("/proc/self/exe", me, sizeof me - 1); me[n > 0 ? n : 0] = 0;
#elif defined(__FreeBSD__)
    const int what[] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1}; size_t n = sizeof me; if (sysctl(what, 4, me, &n, NULL, 0)) me[0] = 0;
#endif
    int desk = 0;
#if defined(__linux__)
    char own[4096]; if (me[0] == '/' && !c_desk_path(own, sizeof own)) { strcpy(me, own); desk = 1; }
#endif
    if (me[0] != '/') return c_say(VU_E_UNSUPPORTED, "where this program is, is not known here");
    for (const char *p = me; *p; p++) if ((uint8_t)*p < ' ' || strchr("\"`$\\%", *p)) return c_say(VU_E_UNSUPPORTED, "%s: a path with such a sign cannot stand in the start menu", me);
    WJBuf b = {NULL, 0, 0};
    c_putf(&b, "[Desktop Entry]\nType=Application\nName=Vcol\nComment=Tables and programs in .vcol files\nExec=\"%s\"%s %%F\nTryExec=%s\nIcon=application-x-vcol\nTerminal=false\nCategories=Office;Database;\n"
        "MimeType=application/x-vcol;application/x-vcol-programs;\n", me, desk ? "" : " app --browser", me);
    *out = c_dup((const char *)b.p, b.n); free(b.p); return CX_OK;
}
static int c_icon_app_is(int *on) {
    *on = 1;
    for (int k = 0; k < 2; k++) {
        char *p = c_icon_dir(c_iapp[k][0], c_iapp[k][1]), *want, have[9000];
        if (!p) return c_icon_home();
        const int rc = c_icon_text(k, &want); if (rc) { free(p); return rc; }
        FILE *f = fopen(p, "rb"); const size_t n = f ? fread(have, 1, sizeof have, f) : 0; if (f) fclose(f);
        if (n != strlen(want) || memcmp(have, want, n)) *on = 0;
        free(p); free(want);
    }
    return CX_OK;
}
static int c_icon_app(void) {
    char *text[2] = {NULL, NULL}; int rc = c_icon_text(0, &text[0]); if (!rc) rc = c_icon_text(1, &text[1]);      /* before anything is written */
    if (!rc) rc = c_icon_on();
    for (int k = 0; !rc && k < 2; k++) {
        char *d = c_icon_dir(c_iapp[k][0], NULL), *p = c_icon_dir(c_iapp[k][0], c_iapp[k][1]), err[600]; int r;
        if (!d || !p) rc = c_icon_home();
        else if ((r = vu_mkdirs(d, err, sizeof err))) rc = c_say(r, "%s", err);
        else { FILE *f = fopen(p, "wb"); int bad = !f || fwrite(text[k], 1, strlen(text[k]), f) != strlen(text[k]); if (f && fclose(f)) bad = 1; if (bad) rc = c_say(errno == EACCES || errno == EPERM ? VU_E_PERM : VU_E_IO, "%s: %s", p, strerror(errno)); }
        free(d); free(p);
    }
    free(text[0]); free(text[1]);
    char *d = rc ? NULL : c_icon_dir(NULL, NULL);
    if (d) c_note("and for opening them:\n  update-desktop-database '%s/applications'", d);
    free(d); return rc;
}
static int c_icon_app_off(void) {
    for (int k = 0; k < 2; k++) {
        char *p = c_icon_dir(c_iapp[k][0], c_iapp[k][1]); if (!p) return c_icon_home();
        const int bad = remove(p) && errno != ENOENT; if (bad) { const int rc = c_say(errno == EACCES || errno == EPERM ? VU_E_PERM : VU_E_IO, "%s: %s", p, strerror(errno)); free(p); return rc; }
        free(p);
    }
    return CX_OK;
}
static int c_icon_off(void) {
    int rc = CX_OK;
    for (size_t k = 0; k < C_IFILES; k++) {
        char *p = c_icon_dir(c_ifiles[k].dir, c_ifiles[k].name);
        if (!p) return c_icon_home();
        if (remove(p) && errno != ENOENT && !rc) rc = c_say(errno == EACCES || errno == EPERM ? VU_E_PERM : VU_E_IO, "%s: %s", p, strerror(errno));
        free(p);
    }
    if (!rc) c_icon_again();
    return rc;
}
#endif
static int c_icon(CArgs *a) {
    const char *w = a->n ? a->pos[0] : "state";
    if (!strcmp(w, "on")) return c_icon_on();
    if (!strcmp(w, "app")) return c_icon_app();
    if (!strcmp(w, "off")) { const int r = c_icon_app_off(); return r ? r : c_icon_off(); }
    if (strcmp(w, "state")) return c_usage("on, app, off or state");
    int on = 0, app = 0, rc = c_icon_state(&on);
    if (!rc && on) rc = c_icon_app_is(&app);
    if (!rc) fprintf(c_file ? c_file : stdout, "%s\n", app ? "app" : on ? "on" : "off");
    return rc;
}
