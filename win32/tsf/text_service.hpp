#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <msctf.h>

#include "ipc_client.hpp"
#include "../common/shared_mode.hpp"

#include <atomic>
#include <string>

namespace wubi::tsf {

extern std::atomic<long> g_dll_ref_count;
extern HMODULE g_hInst;

class TextService final : public ITfTextInputProcessorEx,
                          public ITfThreadMgrEventSink,
                          public ITfKeyEventSink,
                          public ITfCompositionSink,
                          public ITfTextEditSink {
public:
    TextService();
    ~TextService();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfTextInputProcessor
    STDMETHODIMP Activate(ITfThreadMgr* ptim, TfClientId tid) override;
    STDMETHODIMP Deactivate() override;

    // ITfTextInputProcessorEx
    STDMETHODIMP ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD dwFlags) override;

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr* pdim) override;
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* pdimFocus, ITfDocumentMgr* pdimPrevFocus) override;
    STDMETHODIMP OnPushContext(ITfContext* pic) override;
    STDMETHODIMP OnPopContext(ITfContext* pic) override;

    // ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL fForeground) override;
    STDMETHODIMP OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten) override;

    // ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition) override;

    // ITfTextEditSink
    STDMETHODIMP OnEndEdit(ITfContext* pic, TfEditCookie ecReadOnly, ITfEditRecord* pEditRecord) override;

    // Composition helpers used by EditSession
    void apply_edit(TfEditCookie ec, ITfContext* pic, const ipc::Response& resp);
    void end_composition_only(TfEditCookie ec, ITfContext* pic, bool clear_text = true);

private:
    bool init_thread_mgr_sink();
    void uninit_thread_mgr_sink();
    bool init_key_event_sink();
    void uninit_key_event_sink();
    void advise_text_edit_sink(ITfContext* pic);
    void unadvise_text_edit_sink();
    void refresh_cached_input_scope(ITfContext* pic);
    void clear_cached_input_scope();
    void release_composition();

    bool is_context_disabled_or_password(ITfContext* pic) const;
    void sync_live_mode(bool allow_ipc_fallback);
    void request_end_composition_async(ITfContext* pic, bool clear_text = true);
    char translate_vk_ascii(WPARAM vk, LPARAM lParam) const;
    bool predict_eat_key(WPARAM vk, char ascii, bool shift, bool ctrl, bool alt, bool caps_lock) const;

    std::atomic<long> ref_count_{1};
    ITfThreadMgr* thread_mgr_ = nullptr;
    TfClientId client_id_ = TF_CLIENTID_NULL;
    DWORD thread_mgr_sink_cookie_ = TF_INVALID_COOKIE;

    ITfContext* advised_context_ = nullptr;
    DWORD text_edit_sink_cookie_ = TF_INVALID_COOKIE;

    ITfContext* cached_scope_ctx_ = nullptr;
    bool cached_scope_password_ = false;

    ITfComposition* composition_ = nullptr;
    ITfContext* composition_context_ = nullptr;
    IpcClient ipc_;
    ipc::SharedModeReader shared_mode_;

    bool chinese_mode_ = true;
    bool chinese_punct_ = true;
    bool smart_num_punct_ = true;
    uint32_t page_size_ = 5;
    bool has_composition_ = false;
    bool last_key_was_digit_ = false;
    bool in_edit_session_ = false;
};

} // namespace wubi::tsf
