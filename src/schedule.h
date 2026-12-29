// SPDX-License-Identifier: GPL-2.0-or-later
// Daily "off between" window. Times are minutes after local midnight; the window may cross midnight.
#pragma once
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <wctype.h>

inline bool InWindow(int now, int from, int to) {
    return from < to ? now >= from && now < to : from > to && (now >= from || now < to);
}

inline void FormatTime(wchar_t (&s)[16], int m) {
    swprintf_s(s, L"%d:%02d %s", (m / 60 + 11) % 12 + 1, m % 60, m < 720 ? L"AM" : L"PM");
}

// Accepts 8:00 PM, 8pm, 8:30p, 20:00. Without AM/PM, 1 to 12 keeps the half of the day in `m`.
inline bool ParseTime(const wchar_t* s, int& m) {
    auto number = [&](int& v) {
        int n = 0;
        for (v = 0; iswdigit(*s) && n < 3; n++) v = v * 10 + (*s++ - L'0');
        return n;
    };
    auto spaces = [&] { while (*s == L' ') s++; };
    int h, min = 0, n;
    spaces();
    n = number(h);
    if (n < 1 || n > 2) return false;
    if (*s == L':') { s++; if (number(min) != 2) return false; }
    spaces();
    wchar_t half = towupper(*s);
    if (half == L'A' || half == L'P') { s++; if (towupper(*s) == L'M') s++; }
    else half = 0;
    spaces();
    if (*s || h > 23 || min > 59 || (half && (h < 1 || h > 12))) return false;
    if (half || (h >= 1 && h <= 12)) h = h % 12 + ((half ? half == L'P' : m >= 720) ? 12 : 0);
    m = h * 60 + min;
    return true;
}

// The next time the clock reads `minute`, as UTC in 100 ns units. Allows for daylight saving.
// `now` is the same moment as `local`, in UTC.
inline ULONGLONG NextAt(const SYSTEMTIME& local, int minute, ULONGLONG now) {
    SYSTEMTIME t = local, utc;
    FILETIME f;
    t.wHour = t.wMinute = t.wSecond = t.wMilliseconds = 0;
    SystemTimeToFileTime(&t, &f);
    ULONGLONG v = (ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime;
    v += minute * 600000000ULL;
    if (minute <= local.wHour * 60 + local.wMinute) v += 864000000000ULL;
    f = { (DWORD)v, (DWORD)(v >> 32) };
    FileTimeToSystemTime(&f, &t);
    TzSpecificLocalTimeToSystemTime(nullptr, &t, &utc);
    SystemTimeToFileTime(&utc, &f);
    v = (ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime;
    // When clocks go back, an hour happens twice and that was the first one. Use the second.
    while (v <= now) v += 36000000000ULL;
    return v;
}
