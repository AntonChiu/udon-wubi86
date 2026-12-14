#include "text_service.hpp"

#include "../common/paths.hpp"

#include <cstring>

namespace wubi::tsf {

namespace {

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
    EndCompositionEditSession(TextService* svc, ITfContext* ctx)
        : svc_(svc), ctx_(ctx) {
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
        svc_->end_composition_only(ec, ctx_);
        return S_OK;
    }

private:
    std::atomic<long> ref_count_{1};
    TextService* svc_;
    ITfContext* ctx_;
};

bool is_shift_vk(WPARAM vk) noexcept {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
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
    if (composition_) {
        composition_->Release();
        composition_ = nullptr;
    }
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

    ipc::Request act_req;
    act_req.type = ipc::MsgType::TipActivated;
    act_req.modifiers = ((GetKeyState(VK_CAPITAL) & 0x0001) != 0) ? 8u : 0u;
    ipc::Response act_resp;
    if (ipc_.send_request(act_req, act_resp)) {
        chinese_mode_ = act_resp.chinese_mode;
    }
    return S_OK;
}

STDMETHODIMP TextService::Deactivate() {
    ipc::Response resp;
    ipc_.send_request(ipc::Request{ipc::MsgType::TipDeactivated}, resp);

    shared_mode_.close();
    if (composition_) {
        composition_->Release();
        composition_ = nullptr;
    }
    has_composition_ = false;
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

STDMETHODIMP TextService::OnInitDocumentMgr(ITfDocumentMgr*) { return S_OK; }
STDMETHODIMP TextService::OnUninitDocumentMgr(ITfDocumentMgr*) { return S_OK; }
STDMETHODIMP TextService::OnPushContext(ITfContext*) { return S_OK; }
STDMETHODIMP TextService::OnPopContext(ITfContext*) { return S_OK; }

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr*) {
    if (!pdimFocus) {
        has_composition_ = false;
        ipc::Response resp;
        ipc_.send_request(ipc::Request{ipc::MsgType::FocusLost}, resp);
    } else {
        ipc::Request req;
        req.type = ipc::MsgType::TipActivated;
        req.modifiers = ((GetKeyState(VK_CAPITAL) & 0x0001) != 0) ? 8u : 0u;
        ipc::Response resp;
        if (ipc_.send_request(req, resp)) {
            chinese_mode_ = resp.chinese_mode;
        }
    }
    return S_OK;
}

STDMETHODIMP TextService::OnSetFocus(BOOL fForeground) {
    if (!fForeground) {
        has_composition_ = false;
        ipc::Response resp;
        ipc_.send_request(ipc::Request{ipc::MsgType::FocusLost}, resp);
    } else {
        ipc::Request req;
        req.type = ipc::MsgType::TipActivated;
        req.modifiers = ((GetKeyState(VK_CAPITAL) & 0x0001) != 0) ? 8u : 0u;
        ipc::Response resp;
        if (ipc_.send_request(req, resp)) {
            chinese_mode_ = resp.chinese_mode;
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
        if (ascii >= '1' && ascii <= '5') return true;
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
        return true;
    }
    return false;
}

void TextService::sync_live_mode(bool allow_ipc_fallback) {
    uint32_t seq = 0;
    bool cm = chinese_mode_;
    if (shared_mode_.read(cm, seq)) {
        chinese_mode_ = cm;
        return;
    }
    if (allow_ipc_fallback) {
        ipc::Request req;
        req.type = ipc::MsgType::Ping;
        req.modifiers = ((GetKeyState(VK_CAPITAL) & 0x0001) != 0) ? 8u : 0u;
        ipc::Response resp;
        if (ipc_.send_request(req, resp)) {
            chinese_mode_ = resp.chinese_mode;
        }
    }
}

void TextService::end_composition_only(TfEditCookie ec, ITfContext* pic) {
    if (!composition_) {
        return;
    }
    ITfRange* pRange = nullptr;
    if (SUCCEEDED(composition_->GetRange(&pRange)) && pRange) {
        pRange->Collapse(ec, TF_ANCHOR_END);
        if (pic) {
            TF_SELECTION sel{};
            sel.range = pRange;
            sel.style.ase = TF_AE_NONE;
            pic->SetSelection(ec, 1, &sel);
        }
        pRange->Release();
    }
    composition_->EndComposition(ec);
    composition_->Release();
    composition_ = nullptr;
}

void TextService::request_end_composition_async(ITfContext* pic) {
    if (!pic || !composition_) {
        return;
    }
    auto* session = new EndCompositionEditSession(this, pic);
    HRESULT hrSession = S_OK;
    pic->RequestEditSession(client_id_, session, TF_ES_ASYNC | TF_ES_READWRITE, &hrSession);
    session->Release();
}

STDMETHODIMP TextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;

    if (is_shift_vk(wParam) || wParam == VK_CAPITAL) {
        *pfEaten = FALSE;
        return S_OK;
    }

    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const bool caps_lock = (GetKeyState(VK_CAPITAL) & 0x0001) != 0;
    const char ascii = translate_vk_ascii(wParam, lParam);

    const bool could_trigger =
        !ctrl && !alt && !caps_lock &&
        (has_composition_ ||
         (ascii >= 'a' && ascii <= 'z') ||
         (ascii >= 'A' && ascii <= 'Z') ||
         is_punct_ascii(ascii));
    sync_live_mode(could_trigger && !has_composition_);

    if ((has_composition_ || composition_) && (!chinese_mode_ || caps_lock)) {
        has_composition_ = false;
        request_end_composition_async(pic);
    }

    *pfEaten = predict_eat_key(wParam, ascii, shift, ctrl, alt, caps_lock) ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext*, WPARAM, LPARAM, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;
    return S_OK;
}

STDMETHODIMP TextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    if (!pfEaten) return E_INVALIDARG;
    if (is_shift_vk(wParam) || wParam == VK_CAPITAL) {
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
        *pfEaten = FALSE;
        return S_OK;
    }

    ipc::Request req;
    req.type = ipc::MsgType::KeyEvent;
    req.vk = static_cast<uint32_t>(wParam);
    req.ascii = ascii;
    req.modifiers = (shift ? 1u : 0u) | (ctrl ? 2u : 0u) | (alt ? 4u : 0u) | (caps_lock ? 8u : 0u);

    ipc::Response resp;
    if (!ipc_.send_request(req, resp)) {
        *pfEaten = FALSE;
        return S_OK;
    }

    chinese_mode_ = resp.chinese_mode;
    if (!resp.consumed) {
        *pfEaten = FALSE;
        return S_OK;
    }
    has_composition_ = !resp.preedit.empty();
    *pfEaten = TRUE;

    if (pic) {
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
        composition_->Release();
        composition_ = nullptr;
        has_composition_ = false;
        ipc::Response resp;
        ipc_.send_request(ipc::Request{ipc::MsgType::FocusLost}, resp);
    }
    return S_OK;
}

void TextService::apply_edit(TfEditCookie ec, ITfContext* pic, const ipc::Response& resp) {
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
            composition_->Release();
            composition_ = nullptr;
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
        composition_->Release();
        composition_ = nullptr;
    }
}

} // namespace wubi::tsf
