#pragma once

#include <wrl/client.h>
#include <atomic>
#include <utility>

namespace brume {

template<class I, const IID& id, class F, class Signature = decltype(&I::Invoke)>
class Handler;

template<class I, const IID& id, class F, class... Args>
class Handler<I, id, F, HRESULT (STDMETHODCALLTYPE I::*)(Args...)> final : public I {
    std::atomic<ULONG> references{1};
    F fn;
public:
    explicit Handler(F callback) : fn(std::move(callback)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID requested, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (requested != IID_IUnknown && requested != id) return E_NOINTERFACE;
        *out = static_cast<I*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = --references;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE Invoke(Args... args) override {
        try {
            fn(args...);
            return S_OK;
        } catch (...) {
            return E_FAIL;
        }
    }
};

template<class I, const IID& id, class F>
auto callback(F fn) {
    Microsoft::WRL::ComPtr<Handler<I, id, F>> result;
    result.Attach(new Handler<I, id, F>(std::move(fn)));
    return result;
}

template<class T>
Microsoft::WRL::ComPtr<T> query(IUnknown* source, REFIID id) {
    Microsoft::WRL::ComPtr<T> ptr;
    if (source) source->QueryInterface(id, reinterpret_cast<void**>(ptr.GetAddressOf()));
    return ptr;
}

#define HANDLER(Type, ...) callback<Type, IID_##Type>(__VA_ARGS__).Get()
#define QUERY(source, Type) query<Type>(source, IID_##Type)

}
