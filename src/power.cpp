// Alimentation : voir power.h.

#include "power.h"

#include <powrprof.h>
#include <reason.h>  // SHTDN_REASON_*

#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "advapi32.lib")

#ifndef EWX_HYBRID_SHUTDOWN
#define EWX_HYBRID_SHUTDOWN 0x00400000
#endif

namespace {

// Privilège d'arrêt (présent mais désactivé dans le jeton d'un utilisateur ordinaire).
DWORD EnableShutdownPrivilege() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return GetLastError();
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    DWORD err = ERROR_SUCCESS;
    if (!LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid)) err = GetLastError();
    else if (!AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr)) err = GetLastError();
    else err = GetLastError();  // ERROR_NOT_ALL_ASSIGNED : privilège absent du jeton
    CloseHandle(tok);
    return err;
}

// Démarrage rapide de Windows : l'arrêt du menu Démarrer est alors « hybride » (session du noyau
// mise en veille prolongée). On fait de même pour que le démarrage suivant soit aussi rapide.
bool FastStartup() {
    DWORD v = 0, cb = sizeof v;
    return RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Power",
                        L"HiberbootEnabled", RRF_RT_REG_DWORD, nullptr, &v, &cb) == ERROR_SUCCESS &&
           v != 0;
}

}  // namespace

DWORD Power_Do(PowerAction a, HWND owner) {
    if (const DWORD err = EnableShutdownPrivilege()) return err;
    if (a == PowerAction::Sleep) {
        SYSTEM_POWER_CAPABILITIES caps{};
        if (GetPwrCapabilities(&caps) && caps.AoAc) {
            // Veille moderne (S0, sans S3) : SetSuspendState n'y mène pas. Éteindre l'écran, comme un
            // appui bref sur le bouton d'alimentation, y fait entrer.
            DefWindowProcW(owner, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
            return ERROR_SUCCESS;
        }
        return SetSuspendState(FALSE, FALSE, FALSE) ? ERROR_SUCCESS : GetLastError();
    }
    UINT flags = a == PowerAction::Restart ? EWX_REBOOT : EWX_SHUTDOWN | EWX_POWEROFF;
    if (a == PowerAction::Shutdown && FastStartup()) flags |= EWX_HYBRID_SHUTDOWN;
    const DWORD reason = SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED;
    return ExitWindowsEx(flags, reason) ? ERROR_SUCCESS : GetLastError();
}
