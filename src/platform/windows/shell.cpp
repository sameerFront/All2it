#include "platform/windows/shell.h"

#include <commctrl.h>
#include <commoncontrols.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QHash>

#include "platform/windows/win_util.h"

namespace a2::shell {
using Microsoft::WRL::ComPtr;

static QString message(DWORD code) { return QString::fromStdString(win::errorText(code)); }
static QString hresultMessage(HRESULT hr) { return message(HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : static_cast<DWORD>(hr)); }
static std::wstring native(const QString& p) { return QDir::toNativeSeparators(p).toStdWString(); }

struct PidlList {
    std::vector<PIDLIST_ABSOLUTE> items;
    ~PidlList() { for (auto p : items) ILFree(p); }
    HRESULT add(const QString& path) {
        PIDLIST_ABSOLUTE p = nullptr;
        const HRESULT hr = SHParseDisplayName(native(path).c_str(), nullptr, &p, 0, nullptr);
        if (SUCCEEDED(hr)) items.push_back(p);
        return hr;
    }
};

QString open(const QString& path) {
    const std::wstring file = native(path);
    const std::wstring dir = native(QFileInfo(path).path());
    SHELLEXECUTEINFOW i{};
    i.cbSize = sizeof i;
    i.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    i.lpFile = file.c_str();
    i.lpDirectory = dir.c_str();
    i.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&i)) return {};
    const DWORD e = GetLastError();
    if (e == ERROR_CANCELLED) return {};
    if (e == ERROR_NO_ASSOCIATION) return openWith(path, nullptr);
    return message(e);
}

QString revealInExplorer(const QStringList& paths) {
    QHash<QString, QStringList> byFolder;
    for (const auto& p : paths) byFolder[QFileInfo(p).path()] << p;
    QString error;
    int windows = 0;
    for (auto it = byFolder.begin(); it != byFolder.end() && windows < 5; ++it, ++windows) {
        PidlList folder, items;
        HRESULT hr = folder.add(it.key());
        for (const auto& p : it.value()) if (SUCCEEDED(hr)) hr = items.add(p);
        if (SUCCEEDED(hr)) {
            std::vector<PCUITEMID_CHILD> kids;
            for (auto p : items.items) kids.push_back(ILFindLastID(p));
            hr = SHOpenFolderAndSelectItems(folder.items[0], static_cast<UINT>(kids.size()), kids.data(), 0);
        }
        if (FAILED(hr)) error = hresultMessage(hr);
    }
    return error;
}

QString showProperties(const QStringList& paths, HWND owner) {
    if (paths.size() == 1) return SHObjectProperties(owner, SHOP_FILEPATH, native(paths[0]).c_str(), nullptr) ? QString() : message(GetLastError());
    PidlList items;
    for (const auto& p : paths) if (const HRESULT hr = items.add(p); FAILED(hr)) return hresultMessage(hr);
    ComPtr<IShellItemArray> array;
    HRESULT hr = SHCreateShellItemArrayFromIDLists(static_cast<UINT>(items.items.size()), const_cast<PCIDLIST_ABSOLUTE*>(items.items.data()), &array);
    ComPtr<IDataObject> data;
    if (SUCCEEDED(hr)) hr = array->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data));
    if (SUCCEEDED(hr)) hr = SHMultiFileProperties(data.Get(), 0);
    return SUCCEEDED(hr) ? QString() : hresultMessage(hr);
}

QString openWith(const QString& path, HWND owner) {
    const std::wstring p = native(path);
    const OPENASINFO i{p.c_str(), nullptr, OAIF_EXEC | OAIF_ALLOW_REGISTRATION};
    const HRESULT hr = SHOpenWithDialog(owner, &i);
    return SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) ? QString() : hresultMessage(hr);
}

static QImage fromSystemList(int index, int pixels) {
    const int list = pixels <= GetSystemMetrics(SM_CXSMICON) ? SHIL_SMALL : pixels <= GetSystemMetrics(SM_CXICON) ? SHIL_LARGE : pixels <= 48 ? SHIL_EXTRALARGE : SHIL_JUMBO;
    ComPtr<IImageList> images;
    HICON icon = nullptr;
    if (FAILED(SHGetImageList(list, IID_PPV_ARGS(&images))) || FAILED(images->GetIcon(index, ILD_TRANSPARENT, &icon)) || !icon) return {};
    const QImage img = QImage::fromHICON(icon);
    DestroyIcon(icon);
    return img;
}

QImage typeIcon(const QString& ext, bool folder, int pixels) {
    SHFILEINFOW i{};
    const std::wstring name = folder ? L"folder" : ext.isEmpty() ? L"file" : L"file." + ext.toStdWString();
    if (!SHGetFileInfoW(name.c_str(), folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &i, sizeof i, SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX)) return {};
    return fromSystemList(i.iIcon, pixels);
}
QImage driveIcon(const QString& root, int pixels) {
    SHFILEINFOW i{};
    if (!SHGetFileInfoW(native(root + "\\").c_str(), 0, &i, sizeof i, SHGFI_SYSICONINDEX)) return {};
    return fromSystemList(i.iIcon, pixels);
}
QString typeName(const QString& ext, bool folder) {
    SHFILEINFOW i{};
    const std::wstring name = folder ? L"folder" : ext.isEmpty() ? L"file" : L"file." + ext.toStdWString();
    SHGetFileInfoW(name.c_str(), folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &i, sizeof i, SHGFI_USEFILEATTRIBUTES | SHGFI_TYPENAME);
    return QString::fromWCharArray(i.szTypeName);
}

static constexpr const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
bool setStartWithWindows(bool on) {
    if (!on) {
        const LSTATUS r = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"All2it");
        return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
    }
    const std::wstring cmd = L"\"" + native(QCoreApplication::applicationFilePath()) + L"\" --background";
    return RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, L"All2it", REG_SZ, cmd.c_str(), static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}
bool startsWithWindows() { return RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"All2it", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS; }

bool systemUsesDarkTheme() {
    DWORD light = 1, n = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &n);
    return light == 0;
}
void applyWindowTheme(HWND w, bool dark, COLORREF caption, COLORREF text) {
    const BOOL d = dark;
    DwmSetWindowAttribute(w, DWMWA_USE_IMMERSIVE_DARK_MODE, &d, sizeof d);
    DwmSetWindowAttribute(w, DWMWA_CAPTION_COLOR, &caption, sizeof caption);  // Windows 11; Windows 10 ignores it
    DwmSetWindowAttribute(w, DWMWA_TEXT_COLOR, &text, sizeof text);
}

void trimWorkingSet() {
    HeapCompact(GetProcessHeap(), 0);
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}
ProcessUsage processUsage() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m);
    FILETIME c, e, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    return {m.PrivateUsage, m.WorkingSetSize, static_cast<double>(win::fileTime(k) + win::fileTime(u)) / 1e7};
}

}  // namespace a2::shell
