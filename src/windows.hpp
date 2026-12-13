#pragma once

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
using Arguments = std::vector<std::wstring>;
using Tool = std::function<void(const Arguments&)>;

Bytes read_file(const fs::path& path);
std::wstring decode_name(const std::string& text);
std::string utf8(const std::wstring& text);
fs::path choose_file(const wchar_t* title, const wchar_t* label, const wchar_t* pattern);
fs::path choose_folder(const wchar_t* title);
fs::path choose_output(const wchar_t* title, const wchar_t* name, const fs::path& folder);
void report(const std::wstring& message);
void show_report(const std::wstring& message);
int run_tool(const wchar_t* title, const Tool& tool);
Arguments options(const Arguments& args, std::initializer_list<std::wstring> names);
void write_new_file(const fs::path& output, const std::function<void(std::ofstream&)>& write);
