// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_dialogs.hpp"

#include <filesystem>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#include <shellapi.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace kr {

namespace {

#ifdef _WIN32
std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string wide_to_utf8(const wchar_t* ws) {
    if (!ws || !*ws) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<std::size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), n, nullptr, nullptr);
    return out;
}

struct WideFilterEntry {
    std::wstring name;
    std::wstring pattern;
};

std::vector<WideFilterEntry> parse_win_filters(const std::string& filter_spec) {
    std::vector<WideFilterEntry> out;
    std::size_t pos = 0;
    while (pos < filter_spec.size()) {
        std::size_t sep = filter_spec.find(";;", pos);
        if (sep == std::string::npos) sep = filter_spec.size();
        const std::string entry = filter_spec.substr(pos, sep - pos);
        const std::size_t lp = entry.rfind('(');
        const std::size_t rp = entry.rfind(')');
        if (lp != std::string::npos && rp != std::string::npos && rp > lp + 1) {
            WideFilterEntry fe;
            fe.name = utf8_to_wide(entry);
            fe.pattern = utf8_to_wide(entry.substr(lp + 1, rp - lp - 1));
            out.push_back(std::move(fe));
        }
        pos = (sep == filter_spec.size()) ? sep : sep + 2;
    }
    out.push_back({L"All Files (*.*)", L"*.*"});
    return out;
}
#else
bool run_dialog_process(const std::vector<std::string>& argv, std::string& out_stdout) {
    int fds[2];
    if (::pipe(fds) != 0) return false;
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        return false;
    }
    if (pid == 0) {
        ::close(fds[0]);
        ::dup2(fds[1], STDOUT_FILENO);
        ::close(fds[1]);
        std::vector<char*> cargs;
        cargs.reserve(argv.size() + 1);
        for (const auto& s : argv) cargs.push_back(const_cast<char*>(s.c_str()));
        cargs.push_back(nullptr);
        ::execvp(cargs[0], cargs.data());
        ::_exit(127);
    }
    ::close(fds[1]);
    out_stdout.clear();
    char buf[512];
    for (;;) {
        const ssize_t n = ::read(fds[0], buf, sizeof(buf));
        if (n <= 0) break;
        out_stdout.append(buf, static_cast<std::size_t>(n));
    }
    ::close(fds[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    while (!out_stdout.empty() && (out_stdout.back() == '\n' || out_stdout.back() == '\r')) {
        out_stdout.pop_back();
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 && !out_stdout.empty();
}
#endif

}  // namespace

bool gui_pick_path_dialog(GuiDialogMode mode,
                          const std::string& title,
                          const std::string& filter_spec,
                          const std::string& initial_path,
                          std::string& out_selected) {
#ifdef _WIN32
    const HRESULT init_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool need_uninit = SUCCEEDED(init_hr);
    IFileDialog* dlg = nullptr;
    const CLSID clsid = (mode == GuiDialogMode::SaveFile) ? CLSID_FileSaveDialog : CLSID_FileOpenDialog;
    const IID iid = (mode == GuiDialogMode::SaveFile) ? IID_IFileSaveDialog : IID_IFileOpenDialog;
    HRESULT hr = CoCreateInstance(clsid, nullptr, CLSCTX_ALL, iid, reinterpret_cast<void**>(&dlg));
    if (FAILED(hr) || !dlg) {
        if (need_uninit) CoUninitialize();
        return false;
    }

    DWORD opts = 0;
    dlg->GetOptions(&opts);
    opts |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR;
    if (mode == GuiDialogMode::PickFolder) opts |= FOS_PICKFOLDERS;
    else if (mode == GuiDialogMode::OpenFile) opts |= FOS_FILEMUSTEXIST;
    dlg->SetOptions(opts);

    if (!title.empty()) {
        const std::wstring wtitle = utf8_to_wide(title);
        dlg->SetTitle(wtitle.c_str());
    }

    std::vector<WideFilterEntry> wfilters;
    std::vector<COMDLG_FILTERSPEC> specs;
    if (mode != GuiDialogMode::PickFolder) {
        wfilters = parse_win_filters(filter_spec);
        specs.reserve(wfilters.size());
        for (const auto& f : wfilters) {
            specs.push_back({f.name.c_str(), f.pattern.c_str()});
        }
        if (!specs.empty()) {
            dlg->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
            dlg->SetFileTypeIndex(1);
        }
    }

    if (!initial_path.empty()) {
        std::error_code ec;
        fs::path ip(initial_path);
        const fs::path folder = fs::is_directory(ip, ec) ? ip : ip.parent_path();
        if (!folder.empty() && fs::exists(folder, ec)) {
            IShellItem* dir_item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_IShellItem,
                                                      reinterpret_cast<void**>(&dir_item))) && dir_item) {
                dlg->SetFolder(dir_item);
                dir_item->Release();
            }
        }
        if (mode == GuiDialogMode::SaveFile && ip.has_filename()) {
            dlg->SetFileName(ip.filename().c_str());
        }
    }

    bool picked = false;
    if (SUCCEEDED(dlg->Show(nullptr))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR psz = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
                out_selected = wide_to_utf8(psz);
                picked = !out_selected.empty();
                CoTaskMemFree(psz);
            }
            item->Release();
        }
    }
    dlg->Release();
    if (need_uninit) CoUninitialize();
    return picked;
#elif defined(__APPLE__)
    std::string script;
    if (mode == GuiDialogMode::PickFolder) {
        script = "POSIX path of (choose folder with prompt \"Select Folder\")";
    } else if (mode == GuiDialogMode::SaveFile) {
        script = "POSIX path of (choose file name with prompt \"Save File\")";
    } else {
        script = "POSIX path of (choose file with prompt \"Open File\")";
    }
    (void)title;
    (void)filter_spec;
    (void)initial_path;
    return run_dialog_process({"osascript", "-e", script}, out_selected);
#else
    (void)filter_spec;
    std::vector<std::string> zenity_args = {"zenity", "--file-selection", "--title=" + (title.empty() ? "Select Path" : title)};
    if (mode == GuiDialogMode::SaveFile) {
        zenity_args.push_back("--save");
        zenity_args.push_back("--confirm-overwrite");
    } else if (mode == GuiDialogMode::PickFolder) {
        zenity_args.push_back("--directory");
    }
    if (!initial_path.empty()) zenity_args.push_back("--filename=" + initial_path);
    if (run_dialog_process(zenity_args, out_selected)) return true;

    std::vector<std::string> kdialog_args = {"kdialog"};
    if (mode == GuiDialogMode::SaveFile) kdialog_args.push_back("--getsavefilename");
    else if (mode == GuiDialogMode::PickFolder) kdialog_args.push_back("--getexistingdirectory");
    else kdialog_args.push_back("--getopenfilename");
    kdialog_args.push_back(initial_path.empty() ? "." : initial_path);
    return run_dialog_process(kdialog_args, out_selected);
#endif
}

bool gui_open_external_target(const std::string& target) {
    if (target.empty()) return false;
#ifdef _WIN32
    const std::wstring wt = utf8_to_wide(target);
    const HINSTANCE res = ShellExecuteW(nullptr, L"open", wt.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<std::intptr_t>(res) > 32;
#elif defined(__APPLE__)
    const pid_t pid = ::fork();
    if (pid == 0) {
        ::execlp("open", "open", target.c_str(), static_cast<char*>(nullptr));
        ::_exit(127);
    }
    return pid > 0;
#else
    const pid_t pid = ::fork();
    if (pid == 0) {
        ::execlp("xdg-open", "xdg-open", target.c_str(), static_cast<char*>(nullptr));
        ::_exit(127);
    }
    return pid > 0;
#endif
}

}  // namespace kr
