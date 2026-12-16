#pragma once

// msimeui 的 Apple 图形层（Quartz / CoreText / ImageIO 对象）共用的引用计数基础：IUnknown 风格的接口基类、
// IID 查找（__uuidof / IID_PPV_ARGS）、智能指针 msimeui::apple::AppleRef<T>、IStream、PROPVARIANT，以及
// CoCreateInstance（只认 CLSID_ImageIOImagingFactory）。对象有真实的引用计数，QueryInterface 按接口继承链匹配。
//
// 每个接口的 IID 由接口名在编译期散列得到，只要求进程内唯一；需要和外界交换的 GUID（容器格式、像素格式）
// 在 ImageIODecoding.h 里给出与参考实现相同的值。
#include <windows.h>

#include <cstddef>
#include <utility>

#include <atomic>
#include <cstring>
#include <type_traits>

namespace msimeui::apple::com
{
template <class T>
struct InterfaceIid;

constexpr std::uint64_t Fnv1a64(const char *text, std::uint64_t hash = 0xcbf29ce484222325ull)
{
    return *text ? Fnv1a64(text + 1, (hash ^ static_cast<std::uint8_t>(*text)) * 0x100000001b3ull) : hash;
}

constexpr GUID GuidFromName(const char *name)
{
    const std::uint64_t a = Fnv1a64(name);
    const std::uint64_t b = Fnv1a64(name, a ^ 0x9e3779b97f4a7c15ull);
    return GUID{static_cast<std::uint32_t>(a >> 32),
                static_cast<std::uint16_t>(a >> 16),
                static_cast<std::uint16_t>(a),
                {static_cast<std::uint8_t>(b >> 56), static_cast<std::uint8_t>(b >> 48),
                 static_cast<std::uint8_t>(b >> 40), static_cast<std::uint8_t>(b >> 32),
                 static_cast<std::uint8_t>(b >> 24), static_cast<std::uint8_t>(b >> 16),
                 static_cast<std::uint8_t>(b >> 8), static_cast<std::uint8_t>(b)}};
}

template <class T>
inline const IID &IidOf()
{
    return InterfaceIid<std::remove_cv_t<T>>::value;
}
} // namespace msimeui::apple::com

// 声明接口并给它一个 IID：MSIME_COM_INTERFACE(IFoo, IBar) 之后写 struct IFoo : IBar {...}。
// 每个接口里都有 using MsimeParent，QueryInterface 沿它向上匹配。
#define MSIME_COM_IID(Iface)                                                                                           \
    struct Iface;                                                                                                      \
    namespace msimeui::apple::com                                                                                               \
    {                                                                                                                  \
    template <>                                                                                                        \
    struct InterfaceIid<::Iface>                                                                                       \
    {                                                                                                                  \
        static constexpr IID value = GuidFromName(#Iface);                                                             \
    };                                                                                                                 \
    }

#ifndef __uuidof
#define __uuidof(T) (::msimeui::apple::com::IidOf<T>())
#endif
#define IID_IUnknown __uuidof(IUnknown)

#define STDMETHODIMP HRESULT STDMETHODCALLTYPE
#define STDMETHODIMP_(type) type STDMETHODCALLTYPE
#define IFACEMETHODIMP STDMETHODIMP
#define IFACEMETHODIMP_(type) STDMETHODIMP_(type)
#define COM_DECLSPEC_NOTHROW
#define DECLSPEC_UUID(x)
#define DECLSPEC_NOVTABLE
#define MIDL_INTERFACE(x) struct

MSIME_COM_IID(IUnknown)
struct IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **object) = 0;
    virtual ULONG STDMETHODCALLTYPE AddRef() = 0;
    virtual ULONG STDMETHODCALLTYPE Release() = 0;

    template <class Q>
    HRESULT STDMETHODCALLTYPE QueryInterface(Q **object)
    {
        return QueryInterface(__uuidof(Q), reinterpret_cast<void **>(object));
    }

  protected:
    ~IUnknown() = default;
};
using LPUNKNOWN = IUnknown *;

namespace msimeui::apple::detail
{
template <class T>
class AppleRefRef;
}

namespace msimeui::apple::com
{
// IID_PPV_ARGS 的两种实参：裸的 T**，或者 AppleRef 的 operator& 返回的引用对象。
template <class T>
T *PpvTypeOf(T **);
template <class C>
typename C::InterfaceType *PpvTypeOf(msimeui::apple::detail::AppleRefRef<C>);

template <class T>
void **PpvArg(T **pp)
{
    static_assert(std::is_base_of_v<IUnknown, T>, "IID_PPV_ARGS needs a COM interface");
    return reinterpret_cast<void **>(pp);
}
template <class C>
void **PpvArg(msimeui::apple::detail::AppleRefRef<C> ref);

// QueryInterface 的通用实现：沿接口的 MsimeParent 链匹配 IID。
template <class I>
bool MatchInterface(I *self, REFIID riid, void **object)
{
    if (riid == IidOf<I>())
    {
        *object = self;
        return true;
    }
    if constexpr (!std::is_same_v<I, IUnknown>)
    {
        return MatchInterface<typename I::MsimeParent>(self, riid, object);
    }
    return false;
}

// 实现类的基类：ComObject<IFoo2, IBar> 同时实现两条接口链。引用计数从 1 开始，创建函数把这一份
// 引用交给调用方。
template <class... Interfaces>
class ComObject : public Interfaces...
{
  public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **object) override
    {
        if (!object)
        {
            return E_POINTER;
        }
        *object = nullptr;
        if ((MatchInterface<Interfaces>(static_cast<Interfaces *>(this), riid, object) || ...))
        {
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return refCount_.fetch_add(1, std::memory_order_relaxed) + 1;
    }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG remaining = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (remaining == 0)
        {
            delete this;
        }
        return remaining;
    }

    virtual ~ComObject() = default;

  private:
    std::atomic<ULONG> refCount_{1};
};

// 把新建对象（引用计数 1）交给出参。
template <class I, class Impl>
HRESULT Hand(Impl *object, I **out)
{
    if (!out)
    {
        if (object)
        {
            object->Release();
        }
        return E_POINTER;
    }
    *out = object;
    return object ? S_OK : E_OUTOFMEMORY;
}
} // namespace msimeui::apple::com

#define IID_PPV_ARGS(ppType)                                                                                           \
    ::msimeui::apple::com::IidOf<std::remove_pointer_t<decltype(::msimeui::apple::com::PpvTypeOf(ppType))>>(),                         \
        ::msimeui::apple::com::PpvArg(ppType)

// ---------------------------------------------------------------------------------------------
// IStream（内存流与文件流，ImageIO 的输入/输出）
// ---------------------------------------------------------------------------------------------
// LARGE_INTEGER / ULARGE_INTEGER 也可能由 msime_win_sys.h 提供；两边用同一个保护宏。
#ifndef MSIME_LARGE_INTEGER_DEFINED
#define MSIME_LARGE_INTEGER_DEFINED
union LARGE_INTEGER
{
    struct
    {
        DWORD LowPart;
        LONG HighPart;
    };
    LONGLONG QuadPart;
};
union ULARGE_INTEGER
{
    struct
    {
        DWORD LowPart;
        DWORD HighPart;
    };
    ULONGLONG QuadPart;
};
#endif

#define STREAM_SEEK_SET 0
#define STREAM_SEEK_CUR 1
#define STREAM_SEEK_END 2
#define STGC_DEFAULT 0
#define STATFLAG_DEFAULT 0
#define STATFLAG_NONAME 1
#define STG_E_INVALIDFUNCTION (static_cast<HRESULT>(0x80030001u))
#define STG_E_MEDIUMFULL (static_cast<HRESULT>(0x80030070u))
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u

struct STATSTG
{
    LPWSTR pwcsName;
    DWORD type;
    ULARGE_INTEGER cbSize;
};

MSIME_COM_IID(ISequentialStream)
struct ISequentialStream : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE Read(void *buffer, ULONG size, ULONG *read) = 0;
    virtual HRESULT STDMETHODCALLTYPE Write(const void *buffer, ULONG size, ULONG *written) = 0;
};

MSIME_COM_IID(IStream)
struct IStream : public ISequentialStream
{
    using MsimeParent = ISequentialStream;
    virtual HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *newPosition) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER newSize) = 0;
    virtual HRESULT STDMETHODCALLTYPE Commit(DWORD flags) = 0;
    virtual HRESULT STDMETHODCALLTYPE Stat(STATSTG *stat, DWORD flags) = 0;
    virtual HRESULT STDMETHODCALLTYPE Clone(IStream **stream) = 0;
};

// 复制 data 的内容；返回的流引用计数为 1，调用方 Release。和 shlwapi 的 SHCreateMemStream 一样。
IStream *SHCreateMemStream(const BYTE *data, UINT size);

namespace msimeui::apple::com
{
// 读出整个流（从当前位置到末尾）。ImageIO 解码器用。
bool ReadWholeStream(IStream *stream, std::uint8_t **data, size_t *size);
// 打开文件流：write 为 true 时截断写入，否则只读。
HRESULT CreateFileStream(const wchar_t *path, bool write, IStream **stream);
} // namespace msimeui::apple::com

// ---------------------------------------------------------------------------------------------
// PROPVARIANT（ImageIO 元数据读取用到的子集）
// ---------------------------------------------------------------------------------------------
using VARTYPE = unsigned short;
using VARIANT_BOOL = short;
#define VARIANT_TRUE (static_cast<VARIANT_BOOL>(-1))
#define VARIANT_FALSE (static_cast<VARIANT_BOOL>(0))
enum VARENUM : unsigned short
{
    VT_EMPTY = 0,
    VT_NULL = 1,
    VT_I2 = 2,
    VT_I4 = 3,
    VT_R4 = 4,
    VT_R8 = 5,
    VT_BOOL = 11,
    VT_UNKNOWN = 13,
    VT_I1 = 16,
    VT_UI1 = 17,
    VT_UI2 = 18,
    VT_UI4 = 19,
    VT_I8 = 20,
    VT_UI8 = 21,
    VT_LPSTR = 30,
    VT_LPWSTR = 31,
    VT_BLOB = 65,
    VT_CLSID = 72,
    VT_VECTOR = 0x1000,
};

struct CAUB
{
    ULONG cElems;
    UCHAR *pElems;
};
struct CAUI
{
    ULONG cElems;
    USHORT *pElems;
};
struct BLOB
{
    ULONG cbSize;
    BYTE *pBlobData;
};

struct PROPVARIANT
{
    VARTYPE vt;
    WORD wReserved1;
    WORD wReserved2;
    WORD wReserved3;
    union
    {
        CHAR cVal;
        UCHAR bVal;
        SHORT iVal;
        USHORT uiVal;
        LONG lVal;
        ULONG ulVal;
        LONGLONG hVal;
        ULONGLONG uhVal;
        FLOAT fltVal;
        double dblVal;
        VARIANT_BOOL boolVal;
        LPSTR pszVal;
        LPWSTR pwszVal;
        IUnknown *punkVal;
        CLSID *puuid;
        BLOB blob;
        CAUB caub;
        CAUI caui;
    };
};
using LPPROPVARIANT = PROPVARIANT *;
using REFPROPVARIANT = const PROPVARIANT &;

inline void PropVariantInit(PROPVARIANT *value)
{
    std::memset(value, 0, sizeof(*value));
}
HRESULT PropVariantClear(PROPVARIANT *value);

void *CoTaskMemAlloc(SIZE_T size);
void CoTaskMemFree(void *memory);

// ---------------------------------------------------------------------------------------------
// COM 初始化与对象创建。macOS 上没有套间：CoInitializeEx 只计数，CoCreateInstance 只认识
// msimeui 实现的类（CLSID_ImageIOImagingFactory）。
// ---------------------------------------------------------------------------------------------
#define COINIT_MULTITHREADED 0x0
#define COINIT_APARTMENTTHREADED 0x2
#define COINIT_DISABLE_OLE1DDE 0x4
#define CLSCTX_INPROC_SERVER 0x1
#define CLSCTX_ALL 0x17
#define RPC_E_CHANGED_MODE (static_cast<HRESULT>(0x80010106u))
#define REGDB_E_CLASSNOTREG (static_cast<HRESULT>(0x80040154u))
#define CLASS_E_NOAGGREGATION (static_cast<HRESULT>(0x80040110u))

HRESULT CoInitializeEx(void *reserved, DWORD coInit);
HRESULT CoInitialize(void *reserved);
void CoUninitialize();
HRESULT CoCreateInstance(REFCLSID clsid, IUnknown *outer, DWORD context, REFIID riid, void **object);

// ---------------------------------------------------------------------------------------------
// 智能指针
// ---------------------------------------------------------------------------------------------


namespace msimeui::apple
{
template <class T>
class AppleRef;

namespace detail
{
// `&ptr` 的结果：转成 T** / void** 时先释放 ptr 原来持有的对象，和 COM 智能指针的惯例一致。
template <class C>
class AppleRefRef
{
  public:
    using InterfaceType = typename C::InterfaceType;

    explicit AppleRefRef(C *ptr) : ptr_(ptr)
    {
    }

    operator InterfaceType **()
    {
        return ptr_->ReleaseAndGetAddressOf();
    }
    operator void **() const
    {
        return reinterpret_cast<void **>(ptr_->ReleaseAndGetAddressOf());
    }
    operator IUnknown **() const
        requires(!std::is_same_v<InterfaceType, IUnknown>)
    {
        static_assert(std::is_base_of_v<IUnknown, InterfaceType>);
        return reinterpret_cast<IUnknown **>(ptr_->ReleaseAndGetAddressOf());
    }
    operator C *()
    {
        *ptr_ = nullptr;
        return ptr_;
    }
    InterfaceType *operator*()
    {
        return ptr_->Get();
    }
    InterfaceType *const *GetAddressOf() const
    {
        return ptr_->GetAddressOf();
    }
    InterfaceType **ReleaseAndGetAddressOf()
    {
        return ptr_->ReleaseAndGetAddressOf();
    }

  private:
    C *ptr_;
};
} // namespace detail

template <class T>
class AppleRef
{
  public:
    using InterfaceType = T;

    AppleRef() noexcept = default;
    AppleRef(std::nullptr_t) noexcept
    {
    }
    template <class U>
    AppleRef(U *other) noexcept
        requires std::is_convertible_v<U *, T *>
        : ptr_(other)
    {
        InternalAddRef();
    }
    AppleRef(const AppleRef &other) noexcept : ptr_(other.ptr_)
    {
        InternalAddRef();
    }
    template <class U>
    AppleRef(const AppleRef<U> &other) noexcept
        requires std::is_convertible_v<U *, T *>
        : ptr_(other.Get())
    {
        InternalAddRef();
    }
    AppleRef(AppleRef &&other) noexcept : ptr_(other.ptr_)
    {
        other.ptr_ = nullptr;
    }
    template <class U>
    AppleRef(AppleRef<U> &&other) noexcept
        requires std::is_convertible_v<U *, T *>
        : ptr_(other.Detach())
    {
    }
    ~AppleRef()
    {
        InternalRelease();
    }

    AppleRef &operator=(std::nullptr_t) noexcept
    {
        InternalRelease();
        return *this;
    }
    AppleRef &operator=(T *other) noexcept
    {
        if (ptr_ != other)
        {
            AppleRef(other).Swap(*this);
        }
        return *this;
    }
    template <class U>
    AppleRef &operator=(U *other) noexcept
        requires std::is_convertible_v<U *, T *>
    {
        AppleRef(other).Swap(*this);
        return *this;
    }
    AppleRef &operator=(const AppleRef &other) noexcept
    {
        if (ptr_ != other.ptr_)
        {
            AppleRef(other).Swap(*this);
        }
        return *this;
    }
    template <class U>
    AppleRef &operator=(const AppleRef<U> &other) noexcept
        requires std::is_convertible_v<U *, T *>
    {
        AppleRef(other).Swap(*this);
        return *this;
    }
    AppleRef &operator=(AppleRef &&other) noexcept
    {
        AppleRef(std::move(other)).Swap(*this);
        return *this;
    }
    template <class U>
    AppleRef &operator=(AppleRef<U> &&other) noexcept
        requires std::is_convertible_v<U *, T *>
    {
        AppleRef(std::move(other)).Swap(*this);
        return *this;
    }

    void Swap(AppleRef &other) noexcept
    {
        std::swap(ptr_, other.ptr_);
    }
    void Swap(AppleRef &&other) noexcept
    {
        std::swap(ptr_, other.ptr_);
    }

    explicit operator bool() const noexcept
    {
        return ptr_ != nullptr;
    }

    T *Get() const noexcept
    {
        return ptr_;
    }
    T *operator->() const noexcept
    {
        return ptr_;
    }
    detail::AppleRefRef<AppleRef<T>> operator&() noexcept
    {
        return detail::AppleRefRef<AppleRef<T>>(this);
    }
    const detail::AppleRefRef<const AppleRef<T>> operator&() const noexcept = delete;

    T *const *GetAddressOf() const noexcept
    {
        return &ptr_;
    }
    T **GetAddressOf() noexcept
    {
        return &ptr_;
    }
    T **ReleaseAndGetAddressOf() noexcept
    {
        InternalRelease();
        return &ptr_;
    }

    T *Detach() noexcept
    {
        T *ptr = ptr_;
        ptr_ = nullptr;
        return ptr;
    }
    void Attach(T *other)
    {
        if (ptr_ != nullptr)
        {
            ptr_->Release();
        }
        ptr_ = other;
    }
    unsigned long Reset()
    {
        return InternalRelease();
    }

    HRESULT CopyTo(T **out) const
    {
        InternalAddRef();
        *out = ptr_;
        return S_OK;
    }
    HRESULT CopyTo(REFIID riid, void **out) const
    {
        return ptr_ ? ptr_->QueryInterface(riid, out) : E_POINTER;
    }
    template <class U>
    HRESULT CopyTo(U **out) const
    {
        return ptr_ ? ptr_->QueryInterface(__uuidof(U), reinterpret_cast<void **>(out)) : E_POINTER;
    }

    template <class U>
    HRESULT As(detail::AppleRefRef<AppleRef<U>> other) const
    {
        U **out = other;
        return ptr_ ? ptr_->QueryInterface(__uuidof(U), reinterpret_cast<void **>(out)) : E_POINTER;
    }
    template <class U>
    HRESULT As(AppleRef<U> *other) const
    {
        return ptr_ ? ptr_->QueryInterface(__uuidof(U), reinterpret_cast<void **>(other->ReleaseAndGetAddressOf()))
                    : E_POINTER;
    }
    HRESULT AsIID(REFIID riid, AppleRef<IUnknown> *other) const
    {
        return ptr_ ? ptr_->QueryInterface(riid, reinterpret_cast<void **>(other->ReleaseAndGetAddressOf()))
                    : E_POINTER;
    }

  private:
    void InternalAddRef() const noexcept
    {
        if (ptr_ != nullptr)
        {
            ptr_->AddRef();
        }
    }
    unsigned long InternalRelease() noexcept
    {
        unsigned long ref = 0;
        T *temp = ptr_;
        if (temp != nullptr)
        {
            ptr_ = nullptr;
            ref = temp->Release();
        }
        return ref;
    }

    T *ptr_ = nullptr;
};

template <class T, class U>
bool operator==(const AppleRef<T> &a, const AppleRef<U> &b) noexcept
{
    return static_cast<const void *>(a.Get()) == static_cast<const void *>(b.Get());
}
template <class T>
bool operator==(const AppleRef<T> &a, std::nullptr_t) noexcept
{
    return a.Get() == nullptr;
}
template <class T, class U>
bool operator==(const AppleRef<T> &a, U *b) noexcept
{
    return static_cast<const void *>(a.Get()) == static_cast<const void *>(b);
}
template <class T, class U>
bool operator!=(const AppleRef<T> &a, const AppleRef<U> &b) noexcept
{
    return !(a == b);
}
template <class T>
bool operator!=(const AppleRef<T> &a, std::nullptr_t) noexcept
{
    return a.Get() != nullptr;
}
template <class T, class U>
bool operator!=(const AppleRef<T> &a, U *b) noexcept
{
    return !(a == b);
}
template <class T, class U>
bool operator<(const AppleRef<T> &a, const AppleRef<U> &b) noexcept
{
    return static_cast<const void *>(a.Get()) < static_cast<const void *>(b.Get());
}
} // namespace msimeui::apple

namespace msimeui::apple::com
{
template <class C>
void **PpvArg(msimeui::apple::detail::AppleRefRef<C> ref)
{
    return static_cast<void **>(ref);
}
} // namespace msimeui::apple::com
