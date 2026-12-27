#pragma once
#include <windows.h>
#include <initguid.h>
#include <oleacc.h>
#undef INITGUID
#include <guiddef.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace fd {

// Name the real Win32 edit controls even when the address/filter placeholders
// disappear. Clear annotations before the system can reuse a window handle.
inline void NameEdit(HWND edit, const wchar_t* name) {
    if (!edit) return;
    Microsoft::WRL::ComPtr<IAccPropServices> props;
    if (FAILED(CoCreateInstance(CLSID_AccPropServices, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&props)))) return;
    if (name) props->SetHwndPropStr(edit, (DWORD)OBJID_CLIENT, CHILDID_SELF, PROPID_ACC_NAME, name);
    else props->ClearHwndProps(edit, (DWORD)OBJID_CLIENT, CHILDID_SELF, &PROPID_ACC_NAME, 1);
}

constexpr UINT WM_APP_ACCESS = WM_APP + 104;
enum class AccessAction { Focus, Invoke, Select, Add, Remove };

struct AccessibleItem {
    int id = 0;
    RECT bounds{};
    HWND host = nullptr;
    std::wstring name, shortcut, status;
    long type = UIA_ButtonControlTypeId;
    bool enabled = true, selected = false;
};

struct AccessibleFrame {
    HWND window;
    int focus = -1;
    std::vector<AccessibleItem> items;
    const AccessibleItem* Find(int id) const {
        for (const auto& item : items) if (item.id == id) return &item;
        return nullptr;
    }
};

// Expose only realized controls. UI Automation can query from another thread;
// providers see immutable snapshots, never the mutable file list or an App pointer.
class Accessible final : public IRawElementProviderSimple, public IRawElementProviderFragment,
                         public IRawElementProviderFragmentRoot, public IInvokeProvider,
                         public ISelectionItemProvider, public IRawElementProviderHwndOverride,
                         public IValueProvider {
    std::atomic<ULONG> refs_{1};
    const int id_;
    Microsoft::WRL::ComPtr<Accessible> parent_;
    std::atomic<std::shared_ptr<const AccessibleFrame>> frame_;

    Accessible* Root() { return parent_ ? parent_.Get() : this; }
    auto Read() { return Root()->frame_.load(); }
    HRESULT Child(int id, IRawElementProviderFragment** out) {
        if (id == 0) return Root()->QueryInterface(IID_PPV_ARGS(out));
        *out = new (std::nothrow) Accessible(id, Root());
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    HWND Edit() {
        auto frame = Read();
        auto item = frame ? frame->Find(id_) : nullptr;
        return item && item->host && IsChild(frame->window, item->host) ? item->host : nullptr;
    }
    HRESULT Action(AccessAction action) {
        auto frame = Read();
        if (!frame) return UIA_E_ELEMENTNOTAVAILABLE;
        if (id_) {
            auto item = frame->Find(id_);
            if (!item) return UIA_E_ELEMENTNOTAVAILABLE;
            if (!item->enabled) return UIA_E_ELEMENTNOTENABLED;
        }
        return PostMessageW(frame->window, WM_APP_ACCESS, id_, (LPARAM)action) ? S_OK : E_FAIL;
    }
public:
    explicit Accessible(int id = 0, Accessible* parent = nullptr) : id_(id), parent_(parent) {}

    void Publish(std::shared_ptr<const AccessibleFrame> frame) {
        auto old = frame_.exchange(frame);
        if (frame && frame->focus > 0 && (!old || old->focus != frame->focus) && UiaClientsAreListening()) {
            Microsoft::WRL::ComPtr<IRawElementProviderSimple> item;
            item.Attach(new (std::nothrow) Accessible(frame->focus, this));
            if (item) UiaRaiseAutomationEvent(item.Get(), UIA_AutomationFocusChangedEventId);
        }
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IRawElementProviderSimple))
            *out = static_cast<IRawElementProviderSimple*>(this);
        else if (iid == __uuidof(IRawElementProviderFragment))
            *out = static_cast<IRawElementProviderFragment*>(this);
        else if (!id_ && iid == __uuidof(IRawElementProviderFragmentRoot))
            *out = static_cast<IRawElementProviderFragmentRoot*>(this);
        else if (!id_ && iid == __uuidof(IRawElementProviderHwndOverride))
            *out = static_cast<IRawElementProviderHwndOverride*>(this);
        else if (id_ && iid == __uuidof(IValueProvider) && Edit())
            *out = static_cast<IValueProvider*>(this);
        else if (id_ && iid == __uuidof(IInvokeProvider)) {
            auto frame = Read();
            auto item = frame ? frame->Find(id_) : nullptr;
            if (item && !item->host && item->type != UIA_ImageControlTypeId)
                *out = static_cast<IInvokeProvider*>(this);
        }
        else if (id_ && iid == __uuidof(ISelectionItemProvider)) {
            auto frame = Read();
            auto item = frame ? frame->Find(id_) : nullptr;
            if (item && item->type == UIA_ListItemControlTypeId)
                *out = static_cast<ISelectionItemProvider*>(this);
        }
        if (!*out) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = --refs_;
        if (!n) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* out) override {
        auto frame = Read();
        auto item = frame ? frame->Find(id_) : nullptr;
        *out = item && item->host
            ? (ProviderOptions)(ProviderOptions_ServerSideProvider | ProviderOptions_OverrideProvider)
            : ProviderOptions_ServerSideProvider;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverrideProviderForHwnd(HWND window, IRawElementProviderSimple** out) override {
        *out = nullptr;
        auto frame = Read();
        if (!frame) return UIA_E_ELEMENTNOTAVAILABLE;
        for (const auto& item : frame->items) if (window && item.host == window) {
            *out = new (std::nothrow) Accessible(item.id, Root());
            return *out ? S_OK : E_OUTOFMEMORY;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** out) override {
        *out = nullptr;
        auto frame = Read();
        if (!frame) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!id_) return UiaHostProviderFromHwnd(frame->window, out);
        auto item = frame->Find(id_);
        if (!item) return UIA_E_ELEMENTNOTAVAILABLE;
        return item->host ? UiaHostProviderFromHwnd(item->host, out) : S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID pattern, IUnknown** out) override {
        *out = nullptr;
        if (id_ && pattern == UIA_ValuePatternId && Edit()) *out = static_cast<IValueProvider*>(this);
        if (id_ && pattern == UIA_InvokePatternId) {
            auto frame = Read();
            auto item = frame ? frame->Find(id_) : nullptr;
            if (item && !item->host && item->type != UIA_ImageControlTypeId)
                *out = static_cast<IInvokeProvider*>(this);
        }
        if (id_ && pattern == UIA_SelectionItemPatternId) {
            auto frame = Read();
            const auto* item = frame ? frame->Find(id_) : nullptr;
            if (item && item->type == UIA_ListItemControlTypeId)
                *out = static_cast<ISelectionItemProvider*>(this);
        }
        if (*out) AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID property, VARIANT* out) override {
        VariantInit(out);
        auto frame = Read();
        auto item = frame ? frame->Find(id_) : nullptr;
        if (!frame || (id_ && !item)) return UIA_E_ELEMENTNOTAVAILABLE;
        auto string = [&](const wchar_t* text) {
            out->vt = VT_BSTR;
            out->bstrVal = SysAllocString(text);
        };
        auto flag = [&](bool value) {
            out->vt = VT_BOOL;
            out->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
        };
        switch (property) {
        case UIA_ControlTypePropertyId:
            out->vt = VT_I4;
            out->lVal = item ? item->type : UIA_WindowControlTypeId;
            break;
        case UIA_NamePropertyId: string(item ? item->name.c_str() : L"FlowDesk"); break;
        case UIA_AcceleratorKeyPropertyId: if (item) string(item->shortcut.c_str()); break;
        case UIA_ItemStatusPropertyId: if (item) string(item->status.c_str()); break;
        case UIA_IsControlElementPropertyId: case UIA_IsContentElementPropertyId: flag(true); break;
        case UIA_IsKeyboardFocusablePropertyId: case UIA_IsEnabledPropertyId: flag(!item || item->enabled); break;
        case UIA_HasKeyboardFocusPropertyId: flag(frame->focus == id_); break;
        case UIA_IsOffscreenPropertyId: flag(IsIconic(frame->window) != FALSE); break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment** out) override {
        *out = nullptr;
        auto frame = Read();
        if (!frame) return UIA_E_ELEMENTNOTAVAILABLE;
        auto& items = frame->items;
        if (!id_) {
            if (items.empty()) return S_OK;
            if (direction == NavigateDirection_FirstChild) return Child(items.front().id, out);
            if (direction == NavigateDirection_LastChild) return Child(items.back().id, out);
        } else {
            auto item = frame->Find(id_);
            if (!item) return UIA_E_ELEMENTNOTAVAILABLE;
            if (direction == NavigateDirection_Parent) return Child(0, out);
            if (direction == NavigateDirection_NextSibling && item != &items.back()) return Child((item + 1)->id, out);
            if (direction == NavigateDirection_PreviousSibling && item != &items.front()) return Child((item - 1)->id, out);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) override {
        *out = nullptr;
        if (!id_) return S_OK;
        auto frame = Read();
        auto item = frame ? frame->Find(id_) : nullptr;
        if (!item) return UIA_E_ELEMENTNOTAVAILABLE;
        if (item->host) return S_OK;
        *out = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!*out) return E_OUTOFMEMORY;
        LONG index = 0;
        int prefix = UiaAppendRuntimeId, id = id_;
        SafeArrayPutElement(*out, &index, &prefix);
        ++index;
        return SafeArrayPutElement(*out, &index, &id);
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* out) override {
        auto frame = Read();
        if (!frame) return UIA_E_ELEMENTNOTAVAILABLE;
        RECT rect{};
        if (!id_) GetWindowRect(frame->window, &rect);
        else {
            auto item = frame->Find(id_);
            if (!item) return UIA_E_ELEMENTNOTAVAILABLE;
            rect = item->bounds;
            MapWindowPoints(frame->window, nullptr, (POINT*)&rect, 2);
        }
        *out = {(double)rect.left, (double)rect.top, (double)(rect.right - rect.left), (double)(rect.bottom - rect.top)};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
        *out = nullptr;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override { return Action(AccessAction::Focus); }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {
        return Root()->QueryInterface(IID_PPV_ARGS(out));
    }
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override {
        *out = nullptr;
        auto frame = Read();
        if (!frame) return UIA_E_ELEMENTNOTAVAILABLE;
        POINT point{(LONG)x, (LONG)y};
        ScreenToClient(frame->window, &point);
        for (auto it = frame->items.rbegin(); it != frame->items.rend(); ++it)
            if (PtInRect(&it->bounds, point)) return Child(it->id, out);
        return Child(0, out);
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment** out) override {
        *out = nullptr;
        auto frame = Read();
        if (!frame) return UIA_E_ELEMENTNOTAVAILABLE;
        return frame->focus < 0 ? S_OK : Child(frame->focus, out);
    }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* out) override {
        *out = FALSE;
        return Edit() ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* out) override {
        *out = nullptr;
        auto edit = Edit();
        if (!edit) return UIA_E_ELEMENTNOTAVAILABLE;
        const int length = GetWindowTextLengthW(edit);
        std::wstring text(length + 1, L'\0');
        int copied = GetWindowTextW(edit, text.data(), length + 1);
        *out = SysAllocStringLen(text.c_str(), copied);
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR value) override {
        auto edit = Edit();
        if (!edit) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!IsWindowEnabled(edit)) return UIA_E_ELEMENTNOTENABLED;
        if (!value || wcsnlen_s(value, 32768) >= 32768) return E_INVALIDARG;
        return SetWindowTextW(edit, value) ? S_OK : E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE Invoke() override { return Action(AccessAction::Invoke); }
    HRESULT STDMETHODCALLTYPE Select() override { return Action(AccessAction::Select); }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return Action(AccessAction::Add); }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return Action(AccessAction::Remove); }
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* out) override {
        auto frame = Read();
        auto item = frame ? frame->Find(id_) : nullptr;
        if (!item) return UIA_E_ELEMENTNOTAVAILABLE;
        *out = item->selected;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** out) override {
        return Root()->QueryInterface(IID_PPV_ARGS(out));
    }
};

} // namespace fd
