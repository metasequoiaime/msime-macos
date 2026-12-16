// 最小 COM 运行时：内存流 / 文件流、PROPVARIANT、CoInitialize 计数、CoCreateInstance（只认 ImageIO 工厂）。
#include "msimeui/apple/AppleRef.h"
#include "msimeui/apple/ImageIODecoding.h"

#include "imageio_internal.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace msimeui::apple::com
{
std::string WidePathToUtf8(const wchar_t *path)
{
    std::string out;
    if (!path)
    {
        return out;
    }
    for (const wchar_t *p = path; *p; ++p)
    {
        auto cp = static_cast<std::uint32_t>(*p);
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
        {
            cp = 0xFFFD;
        }
        if (cp < 0x80)
        {
            out.push_back(static_cast<char>(cp));
        }
        else if (cp < 0x800)
        {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else if (cp < 0x10000)
        {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

namespace
{
// 内存流：自己持有一份数据。
class MemStream final : public ComObject<IStream>
{
  public:
    MemStream() = default;
    MemStream(const BYTE *data, size_t size) : data_(data, data + size)
    {
    }

    HRESULT STDMETHODCALLTYPE Read(void *buffer, ULONG size, ULONG *read) override
    {
        const size_t available = position_ < data_.size() ? data_.size() - position_ : 0;
        const size_t count = size < available ? size : available;
        if (count > 0)
        {
            std::memcpy(buffer, data_.data() + position_, count);
        }
        position_ += count;
        if (read)
        {
            *read = static_cast<ULONG>(count);
        }
        return count == size ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Write(const void *buffer, ULONG size, ULONG *written) override
    {
        if (position_ + size > data_.size())
        {
            data_.resize(position_ + size);
        }
        if (size > 0)
        {
            std::memcpy(data_.data() + position_, buffer, size);
        }
        position_ += size;
        if (written)
        {
            *written = size;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *newPosition) override
    {
        LONGLONG base = 0;
        switch (origin)
        {
        case STREAM_SEEK_SET:
            base = 0;
            break;
        case STREAM_SEEK_CUR:
            base = static_cast<LONGLONG>(position_);
            break;
        case STREAM_SEEK_END:
            base = static_cast<LONGLONG>(data_.size());
            break;
        default:
            return STG_E_INVALIDFUNCTION;
        }
        const LONGLONG target = base + move.QuadPart;
        if (target < 0)
        {
            return STG_E_INVALIDFUNCTION;
        }
        position_ = static_cast<size_t>(target);
        if (newPosition)
        {
            newPosition->QuadPart = static_cast<ULONGLONG>(position_);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER newSize) override
    {
        data_.resize(static_cast<size_t>(newSize.QuadPart));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG *stat, DWORD) override
    {
        if (!stat)
        {
            return E_POINTER;
        }
        std::memset(stat, 0, sizeof(*stat));
        stat->type = 2; // STGTY_STREAM
        stat->cbSize.QuadPart = data_.size();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IStream **stream) override
    {
        if (!stream)
        {
            return E_POINTER;
        }
        auto *clone = new MemStream(data_.data(), data_.size());
        clone->position_ = position_;
        *stream = clone;
        return S_OK;
    }

  private:
    std::vector<BYTE> data_;
    size_t position_ = 0;
};

class FileStream final : public ComObject<IStream>
{
  public:
    explicit FileStream(FILE *file) : file_(file)
    {
    }
    ~FileStream() override
    {
        if (file_)
        {
            std::fclose(file_);
        }
    }

    HRESULT STDMETHODCALLTYPE Read(void *buffer, ULONG size, ULONG *read) override
    {
        const size_t count = std::fread(buffer, 1, size, file_);
        if (read)
        {
            *read = static_cast<ULONG>(count);
        }
        if (count < size && std::ferror(file_))
        {
            return E_FAIL;
        }
        return count == size ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Write(const void *buffer, ULONG size, ULONG *written) override
    {
        const size_t count = std::fwrite(buffer, 1, size, file_);
        if (written)
        {
            *written = static_cast<ULONG>(count);
        }
        return count == size ? S_OK : STG_E_MEDIUMFULL;
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *newPosition) override
    {
        const int whence = origin == STREAM_SEEK_SET ? SEEK_SET : origin == STREAM_SEEK_CUR ? SEEK_CUR : SEEK_END;
        if (origin > STREAM_SEEK_END || fseeko(file_, static_cast<off_t>(move.QuadPart), whence) != 0)
        {
            return STG_E_INVALIDFUNCTION;
        }
        if (newPosition)
        {
            newPosition->QuadPart = static_cast<ULONGLONG>(ftello(file_));
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override
    {
        return std::fflush(file_) == 0 ? S_OK : E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG *stat, DWORD) override
    {
        if (!stat)
        {
            return E_POINTER;
        }
        std::memset(stat, 0, sizeof(*stat));
        stat->type = 2;
        const off_t current = ftello(file_);
        fseeko(file_, 0, SEEK_END);
        stat->cbSize.QuadPart = static_cast<ULONGLONG>(ftello(file_));
        fseeko(file_, current, SEEK_SET);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IStream **) override
    {
        return E_NOTIMPL;
    }

  private:
    FILE *file_;
};

int g_comInitCount = 0;
} // namespace

bool ReadWholeStream(IStream *stream, std::uint8_t **data, size_t *size)
{
    if (!stream || !data || !size)
    {
        return false;
    }
    std::vector<std::uint8_t> bytes;
    std::uint8_t chunk[65536];
    for (;;)
    {
        ULONG read = 0;
        const HRESULT hr = stream->Read(chunk, sizeof(chunk), &read);
        if (FAILED(hr))
        {
            return false;
        }
        bytes.insert(bytes.end(), chunk, chunk + read);
        if (read < sizeof(chunk))
        {
            break;
        }
    }
    *size = bytes.size();
    *data = static_cast<std::uint8_t *>(std::malloc(bytes.empty() ? 1 : bytes.size()));
    if (!*data)
    {
        return false;
    }
    if (!bytes.empty())
    {
        std::memcpy(*data, bytes.data(), bytes.size());
    }
    return true;
}

HRESULT CreateFileStream(const wchar_t *path, bool write, IStream **stream)
{
    if (!path || !stream)
    {
        return E_INVALIDARG;
    }
    *stream = nullptr;
    const std::string utf8 = WidePathToUtf8(path);
    FILE *file = std::fopen(utf8.c_str(), write ? "wb" : "rb");
    if (!file)
    {
        return HRESULT_FROM_WIN32(2L); // ERROR_FILE_NOT_FOUND
    }
    *stream = new FileStream(file);
    return S_OK;
}
} // namespace msimeui::apple::com

IStream *SHCreateMemStream(const BYTE *data, UINT size)
{
    if (!data && size > 0)
    {
        return nullptr;
    }
    return new msimeui::apple::com::MemStream(data, size);
}

void *CoTaskMemAlloc(SIZE_T size)
{
    return std::malloc(size == 0 ? 1 : size);
}

void CoTaskMemFree(void *memory)
{
    std::free(memory);
}

HRESULT PropVariantClear(PROPVARIANT *value)
{
    if (!value)
    {
        return E_INVALIDARG;
    }
    switch (value->vt)
    {
    case VT_LPSTR:
        CoTaskMemFree(value->pszVal);
        break;
    case VT_LPWSTR:
        CoTaskMemFree(value->pwszVal);
        break;
    case VT_BLOB:
        CoTaskMemFree(value->blob.pBlobData);
        break;
    case VT_CLSID:
        CoTaskMemFree(value->puuid);
        break;
    case VT_UNKNOWN:
        if (value->punkVal)
        {
            value->punkVal->Release();
        }
        break;
    default:
        if (value->vt & VT_VECTOR)
        {
            CoTaskMemFree(value->caub.pElems);
        }
        break;
    }
    PropVariantInit(value);
    return S_OK;
}

HRESULT CoInitializeEx(void *, DWORD)
{
    return msimeui::apple::com::g_comInitCount++ == 0 ? S_OK : S_FALSE;
}

HRESULT CoInitialize(void *reserved)
{
    return CoInitializeEx(reserved, COINIT_APARTMENTTHREADED);
}

void CoUninitialize()
{
    if (msimeui::apple::com::g_comInitCount > 0)
    {
        --msimeui::apple::com::g_comInitCount;
    }
}

HRESULT CoCreateInstance(REFCLSID clsid, IUnknown *outer, DWORD, REFIID riid, void **object)
{
    if (!object)
    {
        return E_POINTER;
    }
    *object = nullptr;
    if (outer)
    {
        return CLASS_E_NOAGGREGATION;
    }
    if (clsid == CLSID_ImageIOImagingFactory)
    {
        ImageIOImagingFactory *factory = msimeui::apple::imageio::CreateImagingFactory();
        if (!factory)
        {
            return E_OUTOFMEMORY;
        }
        const HRESULT hr = factory->QueryInterface(riid, object);
        factory->Release();
        return hr;
    }
    return REGDB_E_CLASSNOTREG;
}
