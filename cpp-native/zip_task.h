#pragma once
#include "zip_extract.h"

namespace fd {

inline std::wstring ChooseZipParent(HWND owner, const std::wstring& parent, const std::wstring& name) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return {};
    FILEOPENDIALOGOPTIONS options{};
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT);
    dialog->SetTitle((L"选择“" + unzip::FolderName(name) + L"”的保存位置").c_str());
    dialog->SetOkButtonLabel(L"解压");
    ComPtr<IShellItem> start, selected;
    if (SUCCEEDED(SHCreateItemFromParsingName(parent.c_str(), nullptr, IID_PPV_ARGS(&start))))
        dialog->SetFolder(start.Get());
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&selected))) return {};
    PWSTR raw = nullptr;
    if (FAILED(selected->GetDisplayName(SIGDN_FILESYSPATH, &raw))) return {};
    std::wstring path(raw);
    CoTaskMemFree(raw);
    return TrimTrailingSlash(path);
}

// The UI owns the dialog and polls two counters. Only the worker touches
// archive handles and writes the result, published once on completion.
class ZipTask {
    ZipProgress progress;
    std::atomic<bool> done{false};
    ZipResult result;
    ComPtr<IProgressDialog> dialog;
    ULONGLONG showAfter = 0;
    std::jthread worker;
public:
    int pane = -1;
    std::wstring source, parent;
    ~ZipTask() { Stop(); }

    bool Busy() const { return worker.joinable(); }
    void Stop() {
        if (worker.joinable()) {
            worker.request_stop();
            worker.join();
        }
        if (dialog) {
            dialog->StopProgressDialog();
            dialog.Reset();
        }
    }

    bool Start(int idx, std::wstring path, std::wstring destination) {
        if (Busy()) return false;
        pane = idx;
        source = std::move(path);
        parent = std::move(destination);
        showAfter = GetTickCount64() + 400;
        done = false;
        progress.written = progress.total = 0;
        try {
            worker = std::jthread([this](std::stop_token token) {
                SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
                try { result = unzip::Extract(source, parent, progress, token); }
                catch (...) { result = {{}, L"无法完成解压。"}; }
                done.store(true, std::memory_order_release);
            });
        } catch (const std::system_error&) { return false; }
        return true;
    }

    std::optional<ZipResult> Poll(HWND owner) {
        if (!Busy()) return {};
        if (done.load(std::memory_order_acquire)) {
            Stop();
            return std::move(result);
        }
        if (!dialog && GetTickCount64() >= showAfter && IsWindowVisible(owner)) {
            showAfter = UINT64_MAX;
            if (SUCCEEDED(CoCreateInstance(CLSID_ProgressDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
                dialog->SetTitle(L"解压 ZIP");
                dialog->SetLine(1, ShortName(source).c_str(), FALSE, nullptr);
                dialog->SetLine(2, parent.c_str(), TRUE, nullptr);
                if (FAILED(dialog->StartProgressDialog(owner, nullptr, PROGDLG_AUTOTIME | PROGDLG_NOMINIMIZE, nullptr)))
                    dialog.Reset();
            }
        }
        if (dialog) {
            if (dialog->HasUserCancelled()) worker.request_stop();
            else dialog->SetProgress64(progress.written, std::max<uint64_t>(1, progress.total.load()));
        }
        return {};
    }
};

} // namespace fd
