#include "windows.hpp"

#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>

using Microsoft::WRL::ComPtr;

namespace {
bool interactive = true;
const wchar_t* application = L"AINavDungeonSRO";

std::wstring decode(const std::string& text, UINT page, DWORD flags)
{
    if (text.empty())
        return {};
    const auto size = static_cast<int>(text.size());
    const int count = MultiByteToWideChar(page, flags, text.data(), size, nullptr, 0);
    if (!count)
        return {};
    std::wstring wide(count, L'\0');
    MultiByteToWideChar(page, flags, text.data(), size, wide.data(), count);
    return wide;
}

fs::path dialog(bool save, bool folder, const wchar_t* title, const wchar_t* label,
                const wchar_t* pattern, const wchar_t* name, const fs::path& start)
{
    ComPtr<IFileDialog> window;
    if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr,
                                CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&window))))
        throw std::runtime_error("No se pudo abrir el selector de Windows.");
    DWORD flags = 0;
    window->GetOptions(&flags);
    window->SetOptions(flags | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : 0));
    window->SetTitle(title);
    if (pattern) {
        const COMDLG_FILTERSPEC filter{label, pattern};
        window->SetFileTypes(1, &filter);
    }
    if (name) {
        window->SetFileName(name);
        window->SetDefaultExtension(L"exe");
    }
    ComPtr<IShellItem> item;
    if (!start.empty() && SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr,
                                                               IID_PPV_ARGS(&item)))) {
        window->SetFolder(item.Get());
        item.Reset();
    }
    const HRESULT shown = window->Show(nullptr);
    if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return {};
    if (FAILED(shown) || FAILED(window->GetResult(&item)))
        throw std::runtime_error("No se pudo obtener la selección.");
    wchar_t* name_buffer = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name_buffer)))
        throw std::runtime_error("No se pudo obtener la ruta.");
    fs::path result(name_buffer);
    CoTaskMemFree(name_buffer);
    return result;
}
}

Bytes read_file(const fs::path& path)
{
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    const auto end = stream.tellg();
    if (end < 0 || static_cast<std::uint64_t>(end) > std::numeric_limits<std::int32_t>::max())
        throw std::runtime_error("No se puede leer el archivo: " + utf8(path.filename().wstring()));
    Bytes data(static_cast<std::size_t>(end));
    stream.seekg(0);
    if (!stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())))
        throw std::runtime_error("Lectura incompleta: " + utf8(path.filename().wstring()));
    return data;
}

std::wstring decode_name(const std::string& text)
{
    if (text.empty())
        return {};
    auto result = decode(text, CP_UTF8, MB_ERR_INVALID_CHARS);
    if (result.empty())
        result = decode(text, 949, MB_ERR_INVALID_CHARS);
    if (result.empty())
        result = decode(text, CP_ACP, 0);
    return result;
}

std::string utf8(const std::wstring& text)
{
    if (text.empty())
        return {};
    const auto size = static_cast<int>(text.size());
    const int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), size, nullptr, 0, nullptr, nullptr);
    std::string result(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), size, result.data(), count, nullptr, nullptr);
    return result;
}

fs::path choose_file(const wchar_t* title, const wchar_t* label, const wchar_t* pattern)
{
    return dialog(false, false, title, label, pattern, nullptr, {});
}

fs::path choose_folder(const wchar_t* title)
{
    return dialog(false, true, title, nullptr, nullptr, nullptr, {});
}

fs::path choose_output(const wchar_t* title, const wchar_t* name, const fs::path& folder)
{
    return dialog(true, false, title, L"Ejecutable", L"*.exe", name, folder);
}

void report(const std::wstring& message)
{
    const auto text = utf8(message + L"\n");
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    DWORD written = 0;
    if (GetConsoleMode(output, &mode)) {
        const auto line = message + L"\r\n";
        WriteConsoleW(output, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    } else if (output && output != INVALID_HANDLE_VALUE) {
        WriteFile(output, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    }
}

void show_report(const std::wstring& message)
{
    if (interactive)
        MessageBoxW(nullptr, message.c_str(), application, MB_OK | MB_ICONINFORMATION);
    else
        report(message);
}

int run_tool(const wchar_t* title, const Tool& tool)
{
    application = title;
    int count = 0;
    const auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv)
        return 1;
    Arguments args(argv + 1, argv + count);
    LocalFree(argv);
    interactive = args.empty();
    if (!interactive && !GetStdHandle(STD_OUTPUT_HANDLE))
        AttachConsole(ATTACH_PARENT_PROCESS);
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int result = 0;
    try {
        tool(args);
    } catch (const std::exception& error) {
        const auto text = decode_name(error.what());
        if (interactive)
            MessageBoxW(nullptr, text.c_str(), title, MB_OK | MB_ICONERROR);
        else
            report(L"Error: " + text);
        result = 1;
    }
    if (SUCCEEDED(apartment))
        CoUninitialize();
    return result;
}

Arguments options(const Arguments& args, std::initializer_list<std::wstring> names)
{
    std::map<std::wstring, std::wstring> values;
    if (args.size() != names.size() * 2)
        throw std::runtime_error("Argumentos inválidos. Usa --help para ver la sintaxis.");
    for (std::size_t i = 0; i < args.size(); i += 2)
        values.emplace(args[i], args[i + 1]);
    Arguments parsed;
    for (const auto& name : names) {
        const auto found = values.find(name);
        if (found == values.end() || found->second.empty())
            throw std::runtime_error("Falta un argumento obligatorio. Usa --help.");
        parsed.push_back(found->second);
    }
    return parsed;
}

void write_new_file(const fs::path& output, const std::function<void(std::ofstream&)>& write)
{
    const fs::path absolute = fs::absolute(output);
    if (fs::exists(absolute))
        throw std::runtime_error("Ya existe: " + utf8(output.filename().wstring()));
    wchar_t path[MAX_PATH]{};
    if (!GetTempFileNameW(absolute.parent_path().c_str(), L"aid", 0, path))
        throw std::runtime_error("No se pudo crear un archivo temporal en la carpeta de salida.");
    try {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        write(stream);
        stream.close();
        if (!MoveFileExW(path, absolute.c_str(), MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("No se pudo guardar: " + utf8(output.filename().wstring()));
    } catch (...) {
        DeleteFileW(path);
        throw;
    }
}
