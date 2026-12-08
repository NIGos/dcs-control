// R107 (R106 F12): the ini readers that were copied around LoadConfig (seven "GetPrivateProfileString + wcstoul"
// bit masks) and the two double readers that disagreed on a bad value (main.cpp's ReadDouble: _wtof, so "abc" or an
// empty value read as 0; color_grade.h's IniD: the default). One rule now:
//   Double  missing, empty or unparsable -> the default (*bad set when the text was there but not a number; the
//           caller logs it). A number followed by junk ("1.5x") reads its number, as wcstod / _wtof did.
//   Int     a Double truncated toward zero (1.9 -> 1, -0.5 -> 0, as static_cast<int>); not finite or outside int's
//           range (nan, inf, 1e10) -> the default (R115 G4: the plain cast of such a value is undefined).
//   Mask    decimal or 0x hex, ANDed with the mask. Missing -> the default; empty or junk -> 0, as before (a key
//           written empty switches every bit off; that is how these keys have always behaved).
//   Int     (R-ini 2026-12-08) a key read as a whole number: the Int rule above, so "abc", "", "nan" and "1e10" give the
//           default (GetPrivateProfileInt read them as 0 or their digits); "5", "-3", "5.7" read 5, -3, 5 as before.
//   Bool    Int != 0, the default counted as 0 / 1.
//   Text    the raw text of a key (a path, a name): missing or empty -> the default; never cut at a short buffer.
// Pure: <windows.h> only, no logging (main.cpp's Log comes later in the unity build).
#pragma once

#include <windows.h>

#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

namespace qvini {

inline double ParseDouble(const wchar_t* text, double dflt, bool* bad = nullptr) {
  if (bad) *bad = false;
  if (!text || !text[0]) return dflt;
  wchar_t* end = nullptr;
  const double v = wcstod(text, &end);
  if (end == text) {
    if (bad) *bad = true;
    return dflt;
  }
  return v;
}

inline double Double(const wchar_t* sec, const wchar_t* key, double dflt, const wchar_t* ini, bool* bad = nullptr) {
  wchar_t b[64] = {};
  GetPrivateProfileStringW(sec, key, L"", b, 64, ini);
  return ParseDouble(b, dflt, bad);
}

// R115 G4: v as an int, or dflt when v is not finite or does not fit (NaN fails both comparisons).
inline int ToInt(double v, int dflt) {
  return v > -2147483649.0 && v < 2147483648.0 ? static_cast<int>(v) : dflt;
}

inline int Int(const wchar_t* sec, const wchar_t* key, int dflt, const wchar_t* ini) {
  return ToInt(Double(sec, key, static_cast<double>(dflt), ini), dflt);
}

inline bool Bool(const wchar_t* sec, const wchar_t* key, bool dflt, const wchar_t* ini) {
  return Int(sec, key, dflt ? 1 : 0, ini) != 0;
}

// The key's whole text (up to `cap` characters), or dflt when it is missing or empty.
inline std::wstring Text(const wchar_t* sec, const wchar_t* key, const wchar_t* ini, const wchar_t* dflt = L"", size_t cap = 32768) {
  std::vector<wchar_t> buf(cap);
  const DWORD n = GetPrivateProfileStringW(sec, key, L"", buf.data(), static_cast<DWORD>(buf.size()), ini);
  return n ? std::wstring(buf.data(), n) : std::wstring(dflt ? dflt : L"");
}

// Text into a caller's buffer (names and lists the caller checks itself); returns the length.
inline size_t TextInto(const wchar_t* sec, const wchar_t* key, const wchar_t* dflt, wchar_t* out, size_t cap, const wchar_t* ini) {
  GetPrivateProfileStringW(sec, key, L"", out, static_cast<DWORD>(cap), ini);
  if (!out[0] && dflt && dflt[0]) wcsncpy_s(out, cap, dflt, _TRUNCATE);
  return wcslen(out);
}

inline uint32_t Mask(const wchar_t* sec, const wchar_t* key, uint32_t dflt, uint32_t mask, const wchar_t* ini) {
  wchar_t d[16];
  swprintf_s(d, L"0x%x", dflt);
  wchar_t b[32] = {};
  GetPrivateProfileStringW(sec, key, d, b, 32, ini);
  return static_cast<uint32_t>(wcstoul(b, nullptr, 0)) & mask;
}

}  // namespace qvini
