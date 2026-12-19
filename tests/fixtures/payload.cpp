#include <windows.h>

// Does nothing; the smoke test only checks that it appears in the target's module list.
BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID)
{
    return TRUE;
}
