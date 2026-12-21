#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

std::filesystem::path GetExePath();
std::filesystem::path GetExeDir();

void LogInit();
void Logf(const wchar_t* fmt, ...);
void LogHr(const wchar_t* what, HRESULT hr);
std::wstring HrToString(HRESULT hr);
std::wstring Utf16(const std::string& s);
std::string Utf8(const std::wstring& s);
