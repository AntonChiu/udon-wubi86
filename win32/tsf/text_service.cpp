#include "text_service.hpp"

#include "../common/paths.hpp"

#include <cwchar>
#include <cstring>
#include <inputscope.h>
#include <iterator>

namespace wubi::tsf {

namespace {

// Matches GUID_PROP_INPUTSCOPE from <inputscope.h> (not exported by uuid.lib)
constexpr GUID kGuidPropInputScope = {
    0x1713dd5a, 0x68e7, 0x4a5b, {0x9a, 0xf6, 0x59, 0x2a, 0x59, 0x5c, 0x77, 0x8d}};

class EditSession final : public ITfEditSession {
public:
    EditSession(TextService* svc, ITfContext* ctx, ipc::Response resp)
        : svc_(svc), ctx_(ctx), resp_(std::move(resp)) {
        svc_->AddRef();
        ctx_->AddRef();
    }

    ~EditSession() {
        ctx_->Release();
        svc_->Release();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override {
        if (!ppvObj) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
            *ppvObj = static_cast<ITfEditSession*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(++ref_count_);
    }

    STDMETHODIMP_(ULONG) Release() override {
        const long c = --ref_count_;
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        svc_->apply_edit(ec, ctx_, resp_);
        return S_OK;
    }

private:
    std::atomic<long> ref_count_{1};
    TextService* svc_;
    ITfContext* ctx_;
    ipc::Response resp_;
};

class EndCompositionEditSession final : public ITfEditSession {
public:
    EndCompositionEditSession(TextService* svc, ITfContext* ctx, bool clear_text)
        : svc_(svc), ctx_(ctx), clear_text_(clear_text) {
        svc_->AddRef();
        ctx_->AddRef();
    }

    ~EndCompositionEditSession() {
        ctx_->Release();
        svc_->Release();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override {
        if (!ppvObj) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
            *ppvObj = static_cast<ITfEditSession*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(++ref_count_);
    }

    STDMETHODIMP_(ULONG) Release() override {
        const long c = --ref_count_;
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        svc_->end_composition_only(ec, ctx_, clear_text_);
        return S_OK;
    }

private:
    std::atomic<long> ref_count_{1};
    TextService* svc_;
    ITfContext* ctx_;
    bool clear_text_ = true;
};

bool is_password_input_scope(InputScope scope) noexcept {
    switch (scope) {
    case IS_PASSWORD:
    case IS_NUMERIC_PASSWORD:
    case IS_NUMERIC_PIN:
    case IS_ALPHANUMERIC_PIN:
    case IS_ALPHANUMERIC_PIN_SET:
        return true;
    default:
        return false;
    }
}

class InputScopeEditSession final : public ITfEditSession {
public:
    InputScopeEditSession(ITfContext* ctx, ITfProperty* prop)
        : ctx_(ctx), prop_(prop) {
        ctx_->AddRef();
        prop_->AddRef();
    }

    ~InputScopeEditSession() {
        prop_->Release();
        ctx_->Release();
    }

    bool is_password() const noexcept { return is_password_; }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override {
        if (!ppvObj) return E_INVALIDARG;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession)) {
            *ppvObj = static_cast<ITfEditSession*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(++ref_count_);
    }

    STDMETHODIMP_(ULONG) Release() override {
        const long c = --ref_count_;
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        ITfRange* pRange = nullptr;
        TF_SELECTION sel{};
        ULONG fetched = 0;
        if (SUCCEEDED(ctx_->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) &&
            fetched == 1 && sel.range) {
            pRange = sel.range;
        } else {
            ctx_->GetStart(ec, &pRange);
        }
        if (!pRange) {
            return S_OK;
        }

        VARIANT var;
        VariantInit(&var);
        if (SUCCEEDED(prop_->GetValue(ec, pRange, &var))) {
            if ((var.vt == VT_UNKNOWN || var.vt == VT_DISPATCH) && var.punkVal) {
                ITfInputScope* pScope = nullptr;
                if (SUCCEEDED(var.punkVal->QueryInterface(IID_ITfInputScope,
                                                          reinterpret_cast<void**>(&pScope))) &&
                    pScope) {
                    InputScope* scopes = nullptr;
                    UINT count = 0;
                    if (SUCCEEDED(pScope->GetInputScopes(&scopes, &count)) && scopes) {
                        for (UINT i = 0; i < count; ++i) {
                            if (is_password_input_scope(scopes[i])) {
                                is_password_ = true;
                                break;
                            }
                        }
                        CoTaskMemFree(scopes);
                    }
                    pScope->Release();
                }
            }
            VariantClear(&var);
        }
        pRange->Release();
        return S_OK;
    }

private:
    std::atomic<long> ref_count_{1};
    ITfContext* ctx_;
    ITfProperty* prop_;
    bool is_password_ = false;
};

struct EditSessionGuard {
    bool& flag;
    bool prev;
    explicit EditSessionGuard(bool& f) noexcept : flag(f), prev(f) { flag = true; }
    ~EditSessionGuard() { flag = prev; }
    EditSessionGuard(const EditSessionGuard&) = delete;
    EditSessionGuard& operator=(const EditSessionGuard&) = delete;
};

bool is_compartment_nonzero(IUnknown* obj, REFGUID guid) {
    if (!obj) {
        return false;
    }
    ITfCompartmentMgr* pCompMgr = nullptr;
    if (FAILED(obj->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&pCompMgr))) || !pCompMgr) {
        return false;
    }
    bool nonzero = false;
    ITfCompartment* pComp = nullptr;
    if (SUCCEEDED(pCompMgr->GetCompartment(guid, &pComp)) && pComp) {
        VARIANT var;
        VariantInit(&var);
        if (SUCCEEDED(pComp->GetValue(&var)) && var.vt == VT_I4 && var.lVal != 0) {
            nonzero = true;
        }
        VariantClear(&var);
        pComp->Release();
    }
    pCompMgr->Release();
    return nonzero;
}

bool is_shift_vk(WPARAM vk) noexcept {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
}

bool is_modifier_vk(WPARAM vk) noexcept {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_LWIN || vk == VK_RWIN ||
           vk == VK_CAPITAL;
}

bool is_digit_key(WPARAM vk, char ascii, bool shift, bool ctrl, bool alt) noexcept {
    return !shift && !ctrl && !alt &&
           ((ascii >= '0' && ascii <= '9') || (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9));
}

bool is_punct_ascii(char ascii) noexcept {
    switch (ascii) {
    case ',':
    case '.':
    case ';':
    case ':':
    case '?':
    case '!':
    case '(':
    case ')':
    case '<':
    case '>':
    case '\\':
    case '"':
    case '\'':
    case '[':
    case ']':
    case '^':
    case '_':
    case '~':
    case '`':
    case '$':
        return true;
    default:
        return false;
    }
}

} // namespace

TextService::TextService() : ipc_(g_hInst) {
    ++g_dll_ref_count;
}

TextService::~TextService() {
    clear_cached_input_scope();
    if (advised_context_) {
        advised_context_->Release();
        advised_context_ = nullptr;
    }
    release_composition();
    if (thread_mgr_) {
        thread_mgr_->Release();
        thread_mgr_ = nullptr;
    }
    --g_dll_ref_count;
}

STDMETHODIMP TextService::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;

    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITfTextInputProcessor) ||
        IsEqualIID(riid, IID_ITfTextInputProcessorEx)) {
        *ppvObj = static_cast<ITfTextInputProcessorEx*>(this);
    } else if (IsEqualIID(riid, IID_ITfThreadMgrEventSink)) {
        *ppvObj = static_cast<ITfThreadMgrEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfKeyEventSink)) {
        *ppvObj = static_cast<ITfKeyEventSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfCompositionSink)) {
        *ppvObj = static_cast<ITfCompositionSink*>(this);
    } else if (IsEqualIID(riid, IID_ITfTextEditSink)) {
        *ppvObj = static_cast<ITfTextEditSink*>(this);
    } else {
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) TextService::AddRef() {
    return static_cast<ULONG>(++ref_count_);
}

STDMETHODIMP_(ULONG) TextService::Release() {
    const long c = --ref_count_;
    if (c == 0) {
        delete this;
    }
    return static_cast<ULONG>(c);
}

STDMETHODIMP TextService::Activate(ITfThreadMgr* ptim, TfClientId tid) {
    return ActivateEx(ptim, tid, 0);
}

STDMETHODIMP TextService::ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD) {
    if (!ptim) return E_INVALIDARG;

    thread_mgr_ = ptim;
    thread_mgr_->AddRef();
    client_id_ = tid;

    if (!init_thread_mgr_sink() || !init_key_event_sink()) {
        Deactivate();
        return E_FAIL;
    }

    ITfDocumentMgr* pdim = nullptr;
    ITfContext* pic = nullptr;
    if (SUCCEEDED(thread_mgr_->GetFocus(&pdim)) && pdim) {
        pdim->GetTop(&pic);
        pdim->Release();
    }
    refresh_cached_input_scope(pic);
    if (pic && is_context_disabled_or_password(pic)) {
        ipc::Response resp;
        ipc_.send_request(ipc::Request{ipc::MsgType::FocusLost}, resp);
    } else {
        if (pic) {
            advise_text_edit_sink(pic);
        }
        ipc::Request act_req;
        act_req.type = ipc::MsgType::TipActivated;
        act_req.modifiers = ((GetKeyState(VK_CAPITAL) & 0x0001) != 0) ? 8u : 0u;
        ipc::Response act_resp;
        if (ipc_.send_request(act_req, act_resp)) {
            chinese_mode_ = act_resp.chinese_mode;
            chinese_punct_ = act_resp.chinese_punctuation;
        }
        sync_live_mode(false);
    }
    if (pic) {
        pic->Release();
    }
    return S_OK;
}

STDMETHODIMP TextService::Deactivate() {
    ipc::Response resp;
    ipc_.send_request(ipc::Request{ipc::MsgType::TipDeactivated}, resp);

    shared_mode_.close();
    release_composition();
    has_composition_ = false;
    last_key_was_digit_ = false;
    clear_cached_input_scope();
    unadvise_text_edit_sink();
    uninit_key_event_sink();
    uninit_thread_mgr_sink();

    if (thread_mgr_) {
        thread_mgr_->Release();
        thread_mgr_ = nullptr;
    }
    client_id_ = TF_CLIENTID_NULL;
    return S_OK;
}

bool TextService::init_thread_mgr_sink() {
    ITfSource* pSource = nullptr;
    if (FAILED(thread_mgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&pSource)))) {
        return false;
    }
    const HRESULT hr = pSource->AdviseSink(
        IID_ITfThreadMgrEventSink,
        static_cast<ITfThreadMgrEventSink*>(this),
        &thread_mgr_sink_cookie_);
    pSource->Release();
    return SUCCEEDED(hr);
}

void TextService::uninit_thread_mgr_sink() {
    if (thread_mgr_ && thread_mgr_sink_cookie_ != TF_INVALID_COOKIE) {
        ITfSource* pSource = nullptr;
        if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&pSource)))) {
            pSource->UnadviseSink(thread_mgr_sink_cookie_);
            pSource->Release();
        }
        thread_mgr_sink_cookie_ = TF_INVALID_COOKIE;
    }
}

bool TextService::init_key_event_sink() {
    ITfKeystrokeMgr* pKeyMgr = nullptr;
    if (FAILED(thread_mgr_->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&pKeyMgr)))) {
        return false;
    }
    const HRESULT hr = pKeyMgr->AdviseKeyEventSink(
        client_id_, static_cast<ITfKeyEventSink*>(this), TRUE);
    pKeyMgr->Release();
    return SUCCEEDED(hr);
}

void TextService::uninit_key_event_sink() {
    if (thread_mgr_) {
        ITfKeystrokeMgr* pKeyMgr = nullptr;
        if (SUCCEEDED(thread_mgr_->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&pKeyMgr)))) {
            pKeyMgr->UnadviseKeyEventSink(client_id_);
            pKeyMgr->Release();
        }
    }
}

void TextService::advise_text_edit_sink(ITfContext* pic) {
    if (pic && pic == advised_context_ && text_edit_sink_cookie_ != TF_INVALID_COOKIE) {
        return;
    }
    unadvise_text_edit_sink();
    if (!pic) {
        return;
    }
    ITfSource* pSource = nullptr;
    if (SUCCEEDED(pic->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&pSource))) && pSource) {
        DWORD cookie = TF_INVALID_COOKIE;
        if (SUCCEEDED(pSource->AdviseSink(IID_ITfTextEditSink, static_cast<ITfTextEditSink*>(this), &cookie)) &&
            cookie != TF_INVALID_COOKIE) {
            advised_context_ = pic;
            advised_context_->AddRef();
            text_edit_sink_cookie_ = cookie;
        }
        pSource->Release();
    }
}

void TextService::unadvise_text_edit_sink() {
    if (advised_context_) {
        if (text_edit_sink_cookie_ != TF_INVALID_COOKIE) {
            ITfSource* pSource = nullptr;
            if (SUCCEEDED(advised_context_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&pSource))) &&
                pSource) {
                pSource->UnadviseSink(text_edit_sink_cookie_);
                pSource->Release();
            }
            text_edit_sink_cookie_ = TF_INVALID_COOKIE;
        }
        advised_context_->Release();
        advised_context_ = nullptr;
    }
}

void TextService::release_composition() {
    if (composition_) {
        composition_->Release();
        composition_ = nullptr;
    }
    if (composition_context_) {
        composition_context_->Release();
        composition_context_ = nullptr;
    }
}

void TextService::clear_cached_input_scope() {
    if (cached_scope_ctx_) {
        cached_scope_ctx_->Release();
        cached_scope_ctx_ = nullptr;
    }
    cached_scope_password_ = false;
}

void TextService::refresh_cached_input_scope(ITfContext* pic) {
    clear_cached_input_scope();
    if (!pic || client_id_ == TF_CLIENTID_NULL || in_edit_session_) {
        return;
    }
    ITfProperty* pProp = nullptr;
    if (SUCCEEDED(pic->GetProperty(kGuidPropInputScope, &pProp)) && pProp) {
        auto* session = new InputScopeEditSession(pic, pProp);
        HRESULT hrSession = S_OK;
        if (SUCCEEDED(pic->RequestEditSession(client_id_, session, TF_ES_SYNC | TF_ES_READ, &hrSession)) &&
            SUCCEEDED(hrSession)) {
            cached_scope_ctx_ = pic;
            cached_scope_ctx_->AddRef();
            cached_scope_password_ = session->is_password();
        }
        session->Release();
        pProp->Release();
    }
}

bool TextService::is_context_disabled_or_password(ITfContext* pic) const {
    if (in_edit_session_) {
        return false;
    }

    if (is_compartment_nonzero(thread_mgr_, GUID_COMPARTMENT_KEYBOARD_DISABLED) ||
        is_compartment_nonzero(thread_mgr_, GUID_COMPARTMENT_EMPTYCONTEXT)) {
        return true;
    }

    if (pic) {
        if (is_compartment_nonzero(pic, GUID_COMPARTMENT_KEYBOARD_DISABLED) ||
            is_compartment_nonzero(pic, GUID_COMPARTMENT_EMPTYCONTEXT)) {
            return true;
        }
        TF_STATUS tfStatus{};
        if (SUCCEEDED(pic->GetStatus(&tfStatus)) && (tfStatus.dwDynamicFlags & TF_SD_READONLY) != 0) {
            return true;
        }
    }

    HWND focus = GetFocus();
    if (focus) {
        wchar_t cls[64]{};
        const int cls_len = GetClassNameW(focus, cls, static_cast<int>(std::size(cls)));
        const bool is_edit_cls =
            cls_len > 0 && (_wcsicmp(cls, L"Edit") == 0 || _wcsnicmp(cls, L"RichEdit", 8) == 0);
        if (is_edit_cls) {
            const LONG_PTR style = GetWindowLongPtrW(focus, GWL_STYLE);
            if ((style & (ES_PASSWORD | ES_READONLY)) != 0) {
                return true;
            }
        }
    }

    if (pic && cached_scope_ctx_ == pic && cached_scope_password_) {
        return true;
    }

    return false;
}

STDMETHODIMP TextService::OnInitDocumentMgr(ITfDocumentMgr*) { return S_OK; }
STDMETHODIMP TextService::OnUninitDocumentMgr(ITfDocumentMgr*) { return S_OK; }

STDMETHODIMP TextService::OnPushContext(ITfContext* pic) {
    if (!pic || !thread_mgr_) {
        return S_OK;
    }
    ITfDocumentMgr* pdim = nullptr;
    if (SUCCEEDED(thread_mgr_->GetFocus(&pdim)) && pdim) {
        ITfContext* top = nullptr;
        if (SUCCEEDED(pdim->GetTop(&top)) && top) {
            if (top == pic) {
                if (composition_ && composition_context_ != pic) {
                    release_composition();
                }
                refresh_cached_input_scope(pic);
                if (is_context_disabled_or_password(pic)) {
                    unadvise_text_edit_sink();
                    has_composition_ = false;
                    last_key_was_digit_ = false;
                    ipc::Response resp;
                    ipc_.send_request(ipc::Request{ipc::MsgType::FocusLost}, resp);
                } else {
                    advise_text_edit_sink(pic);
                }
            }
            top->Release();
        }
        pdim->Release();
    }
    return S_OK;
}

STDMETHODIMP TextService::OnPopContext(ITfContext* pic) {
    if (pic) {
        if (pic == advised_context_) {
            unadvise_text_edit_sink();
        }
        if (pic == cached_scope_ctx_) {
            clear_cached_input_scope();
        }
        if (pic == composition_context_) {
            release_composition();
            has_composition_ = false;
        }
    }
    return S_OK;
}

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr*) {
    unadvise_text_edit_sink();
    ITfContext* pic = nullptr;
    if (pdimFocus) {
        pdimFocus->GetTop(&pic);
    }
    if (composition_ && composition_context_ != pic) {
        release_composition();
    }
    refresh_cached_input_scope(pic);
    if (!pic || is_context_disabled_or_password(pic)) {
        has_composition_ = false;
        last_key_was_digit_ = false;
        ipc::Response resp;
        ipc_.send_request(ipc::Request{ipc::MsgType::FocusLost}, resp);
    } else {
        advise_text_edit_sink(pic);
        ipc::Request req;
        req.type = ipc::MsgType::TipActivated;
        req.modifiers = ((GetKeyState(VK_CAPITAL) & 0x0001) != 0) ? 8u : 0u;
        ipc::Response resp;
        if (ipc_.send_request(req, resp)) {
            chinese_mode_ = resp.chinese_mode;
            chinese_punct_ = resp.chinese_punctuation;
            ipc::SharedModeReader::ModeSnapshot snap;
            if (!shared_mode_.read_snapshot(snap) || snap.chinese_mode != resp.chinese_mode) {
                shared_mode_.close();
            }
        }
        sync_live_mode(false);
    }
    if (pic) {
        pic->Release();
    }
    return S_OK;
}

STDMETHODIMP TextService::OnSetFocus(BOOL fForeground) {
    if (!fForeground) {
        unadvise_text_edit_sink();
        clear_cached_input_scope();
        release_composition();
        has_composition_ = false;
        last_key_was_digit_ = false;
        ipc::Response resp;
        ipc_.send_request(ipc::Request{ipc::MsgType::FocusLost}, resp);
    } else {
        ITfDocumentMgr* pdim = nullptr;
        ITfContext* pic = nullptr;
        if (thread_mgr_ && SUCCEEDED(thread_mgr_->GetFocus(&pdim)) && pdim) {
            pdim->GetTop(&pic);
            pdim->Release();
        }
        if (composition_ && composition_context_ != pic) {
            release_composition();
        }
        refresh_cached_input_scope(pic);
        if (!pic || is_context_disabled_or_password(pic)) {
            unadvise_text_edit_sink();
            has_composition_ = false;
            last_key_was_digit_ = false;
            ipc::Response resp;
            ipc_.send_request(ipc::Request{ipc::MsgType::FocusLost}, resp);
        } else {
            advise_text_edit_sink(pic);
            ipc::Request req;
            req.type = ipc::MsgType::TipActivated;
            req.modifiers = ((GetKeyState(VK_CAPITAL) & 0x0001) != 0) ? 8u : 0u;
            ipc::Response resp;
            if (ipc_.send_request(req, resp)) {
                chinese_mode_ = resp.chinese_mode;
                chinese_punct_ = resp.chinese_punctuation;
                ipc::SharedModeReader::ModeSnapshot snap;
                if (!shared_mode_.read_snapshot(snap) || snap.chinese_mode != resp.chinese_mode) {
                    shared_mode_.close();
                }
            }
            sync_live_mode(false);
        }
        if (pic) {
            pic->Release();
        }
    }
    return S_OK;
}

char TextService::translate_vk_ascii(WPARAM vk, LPARAM lParam) const {
    BYTE ks[256]{};
    GetKeyboardState(ks);
    // Do not let Ctrl/Alt affect ASCII lookup
    ks[VK_CONTROL] = 0;
    ks[VK_LCONTROL] = 0;
    ks[VK_RCONTROL] = 0;
    ks[VK_MENU] = 0;
    ks[VK_LMENU] = 0;
    ks[VK_RMENU] = 0;

    wchar_t buf[4]{};
    const UINT scan = static_cast<UINT>((lParam >> 16) & 0xFF);
    if (ToUnicode(static_cast<UINT>(vk), scan, ks, buf, 4, 0) == 1 && buf[0] < 128) {
        return static_cast<char>(buf[0]);
    }
    if (vk >= 'A' && vk <= 'Z') {
        return static_cast<char>(vk - 'A' + 'a');
    }
    if (vk >= '0' && vk <= '9') {
        return static_cast<char>(vk);
    }
    return 0;
}

bool TextService::predict_eat_key(WPARAM vk, char ascii, bool shift, bool ctrl, bool alt, bool caps_lock) const {
    if (ctrl && !alt && !shift && (vk == VK_OEM_PERIOD || ascii == '.')) {
        return chinese_mode_;
    }
    if (ctrl || alt || !chinese_mode_ || caps_lock) {
        return false;
    }
    const bool is_alpha = (ascii >= 'a' && ascii <= 'z') || (ascii >= 'A' && ascii <= 'Z');
    if (is_alpha) {
        if (shift && !has_composition_) {
            return false;
        }
        return true;
    }
    if (has_composition_) {
        const uint32_t max_page = (page_size_ >= 1 && page_size_ <= 9) ? page_size_ : 5u;
        if (ascii >= '1' && ascii <= static_cast<char>('0' + max_page)) return true;
        if (ascii == '-' || ascii == '=') return true;
        switch (vk) {
        case VK_SPACE:
        case VK_BACK:
        case VK_RETURN:
        case VK_ESCAPE:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_UP:
        case VK_DOWN:
        case VK_LEFT:
        case VK_RIGHT:
            return true;
        default:
            break;
        }
    }
    if (is_punct_ascii(ascii)) {
        if (!has_composition_) {
            if (!chinese_punct_) {
                return false;
            }
            if (smart_num_punct_ && last_key_was_digit_ && (ascii == '.' || ascii == ':')) {
                return false;
            }
        }
        return true;
    }
    return false;
}

void TextService::sync_live_mode(bool allow_ipc_fallback) {
    ipc::SharedModeReader::ModeSnapshot snap;
    if (shared_mode_.read_snapshot(snap)) {
        chinese_mode_ = snap.chinese_mode;
        chinese_punct_ = snap.chinese_punct;
        smart_num_punct_ = snap.smart_num_punct;
        page_size_ = (snap.page_size >= 1 && snap.page_size <= 9) ? snap.page_size : 5u;
        return;
    }
    if (allow_ipc_fallback) {
        ipc::Request req;
        req.type = ipc::MsgType::Ping;
        req.modifiers = ((GetKeyState(VK_CAPITAL) & 0x0001) != 0) ? 8u : 0u;
        ipc::Response resp;
        if (ipc_.send_request(req, resp)) {
            chinese_mode_ = resp.chinese_mode;
            chinese_punct_ = resp.chinese_punctuation;
            shared_mode_.close();
        }
    }
}

void TextService::end_composition_only(TfEditCookie ec, ITfContext* pic, bool clear_text) {
    EditSessionGuard guard(in_edit_session_);
    if (!composition_) {
        return;
    }
    ITfRange* pRange = nullptr;
    if (SUCCEEDED(composition_->GetRange(&pRange)) && pRange) {
        bool sel_inside = false;
        if (pic) {
            TF_SELECTION sel{};
            ULONG fetched = 0;
            if (SUCCEEDED(pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) &&
                fetched == 1 && sel.range) {
                LONG cmp_start = 0;
                LONG cmp_end = 0;
                if (SUCCEEDED(sel.range->CompareStart(ec, pRange, TF_ANCHOR_START, &cmp_start)) &&
                    SUCCEEDED(sel.range->CompareEnd(ec, pRange, TF_ANCHOR_END, &cmp_end))) {
                    sel_inside = (cmp_start >= 0 && cmp_end <= 0);
                }
                sel.range->Release();
            }
        }
        if (clear_text) {
            pRange->SetText(ec, 0, L"", 0);
        }
        if (sel_inside) {
            pRange->Collapse(ec, TF_ANCHOR_END);
            if (pic) {
                TF_SELECTION sel{};
                sel.range = pRange;
                sel.style.ase = TF_AE_NONE;
                pic->SetSelection(ec, 1, &sel);
            }
        }
        pRange->Release();
    }
    composition_->EndComposition(ec);
    release_composition();
}

void TextService::request_end_composition_async(ITfContext* pic, bool clear_text) {
    if (!pic || !composition_) {
        return;
    }
    auto* session = new EndCompositionEditSession(this, pic, clear_text);
    HRESULT hrSession = S_OK;
    pic->RequestEditSession(client_id_, session, TF_ES_ASYNC | TF_ES_READWRITE, &hrSession);
    session->Release();
}

STDMETHODIMP TextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;

    if (wParam == VK_F24 && (has_composition_ || composition_)) {
        *pfEaten = TRUE;
        return S_OK;
    }

    if (is_shift_vk(wParam) || wParam == VK_CAPITAL) {
        *pfEaten = FALSE;
        return S_OK;
    }

    if (is_context_disabled_or_password(pic)) {
        if (has_composition_ || composition_) {
            has_composition_ = false;
            request_end_composition_async(pic, true);
            ipc::Response resp;
            ipc_.send_request(ipc::Request{ipc::MsgType::ResetComposition}, resp);
        }
        last_key_was_digit_ = false;
        *pfEaten = FALSE;
        return S_OK;
    }

    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
    const char ascii = translate_vk_ascii(wParam, lParam);

    const bool is_ctrl_period = ctrl && !alt && !shift && (wParam == VK_OEM_PERIOD || ascii == '.');
    const bool could_trigger =
        is_ctrl_period ||
        (!ctrl && !alt && !caps_lock &&
         (has_composition_ ||
          (ascii >= 'a' && ascii <= 'z') ||
          (ascii >= 'A' && ascii <= 'Z') ||
          is_punct_ascii(ascii)));
    sync_live_mode(could_trigger && !has_composition_);

    if ((has_composition_ || composition_) && (!chinese_mode_ || caps_lock)) {
        has_composition_ = false;
        last_key_was_digit_ = false;
        request_end_composition_async(pic, caps_lock);
        ipc::Response reset_resp;
        ipc_.send_request(ipc::Request{ipc::MsgType::ResetComposition}, reset_resp);
    }

    const bool eaten = predict_eat_key(wParam, ascii, shift, ctrl, alt, caps_lock);
    if (!eaten && !has_composition_ && !is_modifier_vk(wParam)) {
        if (is_digit_key(wParam, ascii, shift, ctrl, alt)) {
            last_key_was_digit_ = true;
        } else if (ascii != '.' && ascii != ':') {
            last_key_was_digit_ = false;
        }
    }
    *pfEaten = eaten ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext*, WPARAM, LPARAM, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP TextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;

    if (wParam == VK_F24 && (has_composition_ || composition_)) {
        const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
        ipc::Request req;
        req.type = ipc::MsgType::ToggleMode;
        req.modifiers = (caps_lock ? 8u : 0u);
        ipc::Response resp;
        if (ipc_.send_request(req, resp)) {
            chinese_mode_ = resp.chinese_mode;
            chinese_punct_ = resp.chinese_punctuation;
            has_composition_ = !resp.preedit.empty();
            last_key_was_digit_ = false;
            if (pic) {
                EditSessionGuard guard(in_edit_session_);
                auto* session = new EditSession(this, pic, std::move(resp));
                HRESULT hrSession = S_OK;
                pic->RequestEditSession(client_id_, session, TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
                session->Release();
            }
        }
        *pfEaten = TRUE;
        return S_OK;
    }

    if (is_shift_vk(wParam) || wParam == VK_CAPITAL) {
        *pfEaten = FALSE;
        return S_OK;
    }

    if (is_context_disabled_or_password(pic)) {
        if (has_composition_ || composition_) {
            has_composition_ = false;
            request_end_composition_async(pic);
            ipc::Response resp;
            ipc_.send_request(ipc::Request{ipc::MsgType::ResetComposition}, resp);
        }
        last_key_was_digit_ = false;
        *pfEaten = FALSE;
        return S_OK;
    }

    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
    const char ascii = translate_vk_ascii(wParam, lParam);

    sync_live_mode(false);
    if (!predict_eat_key(wParam, ascii, shift, ctrl, alt, caps_lock)) {
        if (!has_composition_ && !is_modifier_vk(wParam)) {
            last_key_was_digit_ = is_digit_key(wParam, ascii, shift, ctrl, alt);
        }
        *pfEaten = FALSE;
        return S_OK;
    }

    if (ctrl && !alt && !shift && (wParam == VK_OEM_PERIOD || ascii == '.') && chinese_mode_) {
        ipc::Request req;
        req.type = ipc::MsgType::TogglePunctuation;
        req.vk = static_cast<uint32_t>(wParam);
        req.ascii = ascii;
        req.modifiers = (caps_lock ? 8u : 0u);
        ipc::Response resp;
        if (!ipc_.send_request(req, resp)) {
            *pfEaten = FALSE;
            return S_OK;
        }
        chinese_mode_ = resp.chinese_mode;
        chinese_punct_ = resp.chinese_punctuation;
        last_key_was_digit_ = false;
        const bool had_comp = has_composition_;
        const bool now_comp = !resp.preedit.empty();
        has_composition_ = now_comp;
        *pfEaten = TRUE;
        if (pic && (!resp.commit_text.empty() || had_comp != now_comp)) {
            EditSessionGuard guard(in_edit_session_);
            auto* session = new EditSession(this, pic, std::move(resp));
            HRESULT hrSession = S_OK;
            pic->RequestEditSession(client_id_, session, TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
            session->Release();
        }
        return S_OK;
    }

    ipc::Request req;
    req.type = ipc::MsgType::KeyEvent;
    req.vk = static_cast<uint32_t>(wParam);
    req.ascii = ascii;
    req.modifiers = (shift ? 1u : 0u) |
                    (ctrl ? 2u : 0u) |
                    (alt ? 4u : 0u) |
                    (caps_lock ? 8u : 0u) |
                    (last_key_was_digit_ ? 16u : 0u);

    ipc::Response resp;
    if (!ipc_.send_request(req, resp)) {
        if (!has_composition_ && !is_modifier_vk(wParam)) {
            last_key_was_digit_ = is_digit_key(wParam, ascii, shift, ctrl, alt);
        }
        *pfEaten = FALSE;
        return S_OK;
    }

    chinese_mode_ = resp.chinese_mode;
    chinese_punct_ = resp.chinese_punctuation;
    if (!resp.consumed) {
        if (!has_composition_ && !is_modifier_vk(wParam)) {
            last_key_was_digit_ = is_digit_key(wParam, ascii, shift, ctrl, alt);
        }
        *pfEaten = FALSE;
        return S_OK;
    }
    has_composition_ = !resp.preedit.empty();
    if (has_composition_ || !resp.commit_text.empty()) {
        last_key_was_digit_ = false;
    } else if (!is_modifier_vk(wParam)) {
        last_key_was_digit_ = is_digit_key(wParam, ascii, shift, ctrl, alt);
    }
    *pfEaten = TRUE;

    if (pic) {
        EditSessionGuard guard(in_edit_session_);
        auto* session = new EditSession(this, pic, std::move(resp));
        HRESULT hrSession = S_OK;
        pic->RequestEditSession(client_id_, session, TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
        session->Release();
    }
    return S_OK;
}

STDMETHODIMP TextService::OnKeyUp(ITfContext*, WPARAM, LPARAM, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP TextService::OnPreservedKey(ITfContext*, REFGUID, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP TextService::OnCompositionTerminated(TfEditCookie, ITfComposition* pComposition) {
    if (composition_ && composition_ == pComposition) {
        release_composition();
        has_composition_ = false;
        last_key_was_digit_ = false;
        if (!in_edit_session_) {
            ipc::Response resp;
            ipc_.send_request(ipc::Request{ipc::MsgType::ResetComposition}, resp);
        }
    }
    return S_OK;
}

STDMETHODIMP TextService::OnEndEdit(ITfContext* pic, TfEditCookie ecReadOnly, ITfEditRecord* pEditRecord) {
    if (in_edit_session_ || !composition_ || !pEditRecord || !pic) {
        return S_OK;
    }

    ITfRange* compRange = nullptr;
    if (FAILED(composition_->GetRange(&compRange)) || !compRange) {
        return S_OK;
    }

    bool should_reset = false;
    BOOL sel_changed = FALSE;
    if (SUCCEEDED(pEditRecord->GetSelectionStatus(&sel_changed)) && sel_changed) {
        TF_SELECTION sel{};
        ULONG fetched = 0;
        if (SUCCEEDED(pic->GetSelection(ecReadOnly, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) &&
            fetched == 1 && sel.range) {
            LONG cmp_start = 0;
            LONG cmp_end = 0;
            if (SUCCEEDED(sel.range->CompareStart(ecReadOnly, compRange, TF_ANCHOR_START, &cmp_start)) &&
                SUCCEEDED(sel.range->CompareEnd(ecReadOnly, compRange, TF_ANCHOR_END, &cmp_end))) {
                if (cmp_start < 0 || cmp_end > 0) {
                    should_reset = true;
                }
            }
            sel.range->Release();
        }
    }

    if (!should_reset) {
        IEnumTfRanges* pEnum = nullptr;
        if (SUCCEEDED(pEditRecord->GetTextAndPropertyUpdates(TF_GTP_INCL_TEXT, nullptr, 0, &pEnum)) && pEnum) {
            ITfRange* changedRange = nullptr;
            ULONG fetched = 0;
            while (pEnum->Next(1, &changedRange, &fetched) == S_OK && fetched == 1 && changedRange) {
                LONG cmp_start = 0;
                LONG cmp_end = 0;
                if (SUCCEEDED(changedRange->CompareStart(ecReadOnly, compRange, TF_ANCHOR_START, &cmp_start)) &&
                    SUCCEEDED(changedRange->CompareEnd(ecReadOnly, compRange, TF_ANCHOR_END, &cmp_end))) {
                    if (cmp_start < 0 || cmp_end > 0) {
                        should_reset = true;
                    }
                }
                changedRange->Release();
                if (should_reset) {
                    break;
                }
            }
            pEnum->Release();
        }
    }

    compRange->Release();

    if (should_reset) {
        has_composition_ = false;
        last_key_was_digit_ = false;
        request_end_composition_async(pic);
        ipc::Response resp;
        ipc_.send_request(ipc::Request{ipc::MsgType::ResetComposition}, resp);
    }
    return S_OK;
}

void TextService::apply_edit(TfEditCookie ec, ITfContext* pic, const ipc::Response& resp) {
    EditSessionGuard guard(in_edit_session_);
    if (!pic) {
        return;
    }
    if (composition_ && composition_context_ != pic) {
        release_composition();
    }
    auto update_caret_from_range = [&](ITfRange* pRange) {
        if (!pRange) return;
        ITfContextView* pView = nullptr;
        if (SUCCEEDED(pic->GetActiveView(&pView)) && pView) {
            RECT rc{};
            BOOL clipped = FALSE;
            if (SUCCEEDED(pView->GetTextExt(ec, pRange, &rc, &clipped))) {
                ipc::Request caret_req;
                caret_req.type = ipc::MsgType::UpdateCaret;
                caret_req.caret_x = rc.left;
                caret_req.caret_y = rc.top;
                caret_req.caret_h = rc.bottom - rc.top;
                ipc::Response dummy;
                ipc_.send_request(caret_req, dummy);
            }
            pView->Release();
        }
    };

    // 1. If we have commit text, put it into current composition (or insert at selection) and end composition
    if (!resp.commit_text.empty()) {
        const std::wstring wcommit = win::utf8_to_wide(resp.commit_text);
        if (composition_) {
            ITfRange* pRange = nullptr;
            if (SUCCEEDED(composition_->GetRange(&pRange)) && pRange) {
                pRange->SetText(ec, 0, wcommit.c_str(), static_cast<LONG>(wcommit.size()));
                pRange->Collapse(ec, TF_ANCHOR_END);
                TF_SELECTION sel{};
                sel.range = pRange;
                sel.style.ase = TF_AE_NONE;
                pic->SetSelection(ec, 1, &sel);
                update_caret_from_range(pRange);
                pRange->Release();
            }
            composition_->EndComposition(ec);
            release_composition();
        } else {
            ITfInsertAtSelection* pInsert = nullptr;
            if (SUCCEEDED(pic->QueryInterface(IID_ITfInsertAtSelection, reinterpret_cast<void**>(&pInsert))) && pInsert) {
                ITfRange* pRange = nullptr;
                if (SUCCEEDED(pInsert->InsertTextAtSelection(
                        ec, 0, wcommit.c_str(), static_cast<LONG>(wcommit.size()), &pRange)) &&
                    pRange) {
                    pRange->Collapse(ec, TF_ANCHOR_END);
                    TF_SELECTION sel{};
                    sel.range = pRange;
                    sel.style.ase = TF_AE_NONE;
                    pic->SetSelection(ec, 1, &sel);
                    update_caret_from_range(pRange);
                    pRange->Release();
                }
                pInsert->Release();
            }
        }
    }

    // 2. If there is an active preedit, start or update composition
    if (!resp.preedit.empty()) {
        const std::wstring wpre = win::utf8_to_wide(resp.preedit);
        if (!composition_) {
            ITfInsertAtSelection* pInsert = nullptr;
            ITfContextComposition* pCtxComp = nullptr;
            if (SUCCEEDED(pic->QueryInterface(IID_ITfInsertAtSelection, reinterpret_cast<void**>(&pInsert))) &&
                SUCCEEDED(pic->QueryInterface(IID_ITfContextComposition, reinterpret_cast<void**>(&pCtxComp)))) {
                ITfRange* pRange = nullptr;
                if (SUCCEEDED(pInsert->InsertTextAtSelection(
                        ec, TF_IAS_QUERYONLY, nullptr, 0, &pRange)) &&
                    pRange) {
                    ITfComposition* pComp = nullptr;
                    if (SUCCEEDED(pCtxComp->StartComposition(
                            ec, pRange, static_cast<ITfCompositionSink*>(this), &pComp)) &&
                        pComp) {
                        composition_ = pComp;
                        composition_context_ = pic;
                        composition_context_->AddRef();
                    }
                    pRange->Release();
                }
            }
            if (pInsert) pInsert->Release();
            if (pCtxComp) pCtxComp->Release();
        }

        if (composition_) {
            ITfRange* pRange = nullptr;
            if (SUCCEEDED(composition_->GetRange(&pRange)) && pRange) {
                pRange->SetText(ec, 0, wpre.c_str(), static_cast<LONG>(wpre.size()));
                update_caret_from_range(pRange);
                pRange->Collapse(ec, TF_ANCHOR_END);
                TF_SELECTION sel{};
                sel.range = pRange;
                sel.style.ase = TF_AE_NONE;
                pic->SetSelection(ec, 1, &sel);
                pRange->Release();
            }
        }
    } else if (composition_) {
        // Preedit became empty without commit_text (e.g. Backspace to empty or Esc)
        ITfRange* pRange = nullptr;
        if (SUCCEEDED(composition_->GetRange(&pRange)) && pRange) {
            pRange->SetText(ec, 0, L"", 0);
            pRange->Collapse(ec, TF_ANCHOR_START);
            TF_SELECTION sel{};
            sel.range = pRange;
            sel.style.ase = TF_AE_NONE;
            pic->SetSelection(ec, 1, &sel);
            pRange->Release();
        }
        composition_->EndComposition(ec);
        release_composition();
    }
}

} // namespace wubi::tsf
