// (stand-in: see windows.h here)
#pragma once
#include "windows.h"

inline HANDLE AvSetMmThreadCharacteristicsW(LPCWSTR, DWORD*) { return nullptr; }
inline BOOL AvRevertMmThreadCharacteristics(HANDLE) { return TRUE; }
