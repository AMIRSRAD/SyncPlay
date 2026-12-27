#include "FileDialogs.h"

#include <QCoreApplication>
#include <QDir>
#include <atomic>
#include <shobjidl.h>
#include <thread>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace FileDialogs {
static std::atomic<bool> g_open{false};

static QStringList show(HWND owner, const Request& r) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return {};
    DWORD options = 0;
    dialog->GetOptions(&options);
    options |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | (r.many ? FOS_ALLOWMULTISELECT : 0) | (r.folder ? FOS_PICKFOLDERS : 0);
    dialog->SetOptions(options);
    dialog->SetTitle(reinterpret_cast<LPCWSTR>(r.title.utf16()));
    dialog->SetClientGuid(r.remember);
    std::vector<std::wstring> text;
    for (const auto& [name, pattern] : r.filters) {
        text.push_back(name.toStdWString());
        text.push_back(pattern.toStdWString());
    }
    std::vector<COMDLG_FILTERSPEC> specs;
    for (size_t i = 0; i < text.size(); i += 2)
        specs.push_back({text[i].c_str(), text[i + 1].c_str()});
    if (!specs.empty())
        dialog->SetFileTypes(UINT(specs.size()), specs.data());
    if (!r.startIn.isEmpty()) {
        ComPtr<IShellItem> folder;
        const std::wstring path = QDir::toNativeSeparators(r.startIn).toStdWString();
        if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&folder))))
            r.alwaysStartThere ? dialog->SetFolder(folder.Get()) : dialog->SetDefaultFolder(folder.Get());
    }
    if (FAILED(dialog->Show(owner)))
        return {};
    ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (FAILED(dialog->GetResults(&items)) || FAILED(items->GetCount(&count)))
        return {};
    QStringList paths;
    for (DWORD i = 0; i < count; ++i) {
        ComPtr<IShellItem> item;
        PWSTR path = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
            paths << QString::fromWCharArray(path);
            CoTaskMemFree(path);
        }
    }
    return paths;
}

void open(HWND owner, const Request& r, std::function<void(QStringList)> done) {
    if (g_open.exchange(true))
        return;
    std::thread([owner, r, done = std::move(done)]() mutable {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        const QStringList paths = show(owner, r);
        if (SUCCEEDED(com))
            CoUninitialize();
        g_open = false;
        if (!paths.isEmpty() && qApp)
            QMetaObject::invokeMethod(qApp, [done = std::move(done), paths] { done(paths); }, Qt::QueuedConnection);
    }).detach();
}
} // namespace FileDialogs
