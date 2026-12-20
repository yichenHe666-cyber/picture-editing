#include "ocr.h"

#include <QImage>
#include <QRect>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <QVector>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <asyncinfo.h>
#include <combaseapi.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>

#include <cstring>

namespace h2d {
namespace {

template <typename T>
class ComPtr {
  public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr &) = delete;
    ComPtr &operator=(const ComPtr &) = delete;
    ComPtr(ComPtr &&other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr &operator=(ComPtr &&other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    T *get() const { return ptr_; }
    T *operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }
    T **put() {
        reset();
        return &ptr_;
    }
    void attach(T *raw) {
        reset();
        ptr_ = raw;
    }
    void reset() {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

  private:
    T *ptr_ = nullptr;
};

// Load WinRT entry points directly from combase.dll so MinGW builds do not
// depend on libruntimeobject.a's API-set import thunks.
struct CombaseApi {
    using RoInitializeFn = HRESULT(WINAPI *)(RO_INIT_TYPE);
    using RoUninitializeFn = void(WINAPI *)();
    using RoGetActivationFactoryFn = HRESULT(WINAPI *)(HSTRING, REFIID, void **);
    using WindowsCreateStringFn = HRESULT(WINAPI *)(PCNZWCH, UINT32, HSTRING *);
    using WindowsDeleteStringFn = HRESULT(WINAPI *)(HSTRING);
    using WindowsGetStringRawBufferFn = PCWSTR(WINAPI *)(HSTRING, UINT32 *);

    RoInitializeFn roInitialize = nullptr;
    RoUninitializeFn roUninitialize = nullptr;
    RoGetActivationFactoryFn roGetActivationFactory = nullptr;
    WindowsCreateStringFn windowsCreateString = nullptr;
    WindowsDeleteStringFn windowsDeleteString = nullptr;
    WindowsGetStringRawBufferFn windowsGetStringRawBuffer = nullptr;
    bool valid = false;

    static const CombaseApi &instance() {
        static const CombaseApi api = [] {
            CombaseApi a;
            HMODULE mod = LoadLibraryW(L"combase.dll");
            if (!mod)
                return a;
            a.roInitialize = reinterpret_cast<RoInitializeFn>(GetProcAddress(mod, "RoInitialize"));
            a.roUninitialize = reinterpret_cast<RoUninitializeFn>(GetProcAddress(mod, "RoUninitialize"));
            a.roGetActivationFactory = reinterpret_cast<RoGetActivationFactoryFn>(GetProcAddress(mod, "RoGetActivationFactory"));
            a.windowsCreateString = reinterpret_cast<WindowsCreateStringFn>(GetProcAddress(mod, "WindowsCreateString"));
            a.windowsDeleteString = reinterpret_cast<WindowsDeleteStringFn>(GetProcAddress(mod, "WindowsDeleteString"));
            a.windowsGetStringRawBuffer = reinterpret_cast<WindowsGetStringRawBufferFn>(GetProcAddress(mod, "WindowsGetStringRawBuffer"));
            a.valid = a.roInitialize && a.roUninitialize && a.roGetActivationFactory &&
                      a.windowsCreateString && a.windowsDeleteString && a.windowsGetStringRawBuffer;
            return a;
        }();
        return api;
    }
};

class HString {
  public:
    HString() = default;
    explicit HString(const QString &text) {
        const auto &api = CombaseApi::instance();
        if (api.valid)
            api.windowsCreateString(reinterpret_cast<const wchar_t *>(text.utf16()),
                                    static_cast<UINT32>(text.size()), &value_);
    }
    explicit HString(const wchar_t *literal) {
        const auto &api = CombaseApi::instance();
        if (api.valid)
            api.windowsCreateString(literal, static_cast<UINT32>(std::wcslen(literal)), &value_);
    }
    ~HString() { reset(); }
    HString(const HString &) = delete;
    HString &operator=(const HString &) = delete;

    HSTRING get() const { return value_; }
    HSTRING *put() {
        reset();
        return &value_;
    }
    QString toQString() const {
        const auto &api = CombaseApi::instance();
        if (!value_ || !api.valid)
            return {};
        UINT32 len = 0;
        const wchar_t *raw = api.windowsGetStringRawBuffer(value_, &len);
        return raw ? QString::fromWCharArray(raw, static_cast<int>(len)) : QString{};
    }
    void reset() {
        const auto &api = CombaseApi::instance();
        if (value_ && api.valid) {
            api.windowsDeleteString(value_);
            value_ = nullptr;
        }
    }

  private:
    HSTRING value_ = nullptr;
};

class RoInitGuard {
  public:
    RoInitGuard() {
        const auto &api = CombaseApi::instance();
        if (!api.valid)
            return;
        const HRESULT hr = api.roInitialize(RO_INIT_MULTITHREADED);
        uninit_ = SUCCEEDED(hr);
        ok_ = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
    }
    ~RoInitGuard() {
        const auto &api = CombaseApi::instance();
        if (uninit_ && api.valid)
            api.roUninitialize();
    }
    bool ok() const { return ok_; }

  private:
    bool ok_ = false;
    bool uninit_ = false;
};

} // namespace

// Keep COM/WinRT ABI interfaces in a named namespace (external linkage).
// Putting pure-virtual COM interfaces inside an anonymous namespace lets GCC
// -O3 assume no external implementation can inherit from them and devirtualize
// virtual calls into null jumps.
namespace winrt_abi {

struct WinRtRect {
    float x;
    float y;
    float width;
    float height;
};

// Minimal WinRT ABI interface definitions for Windows.Media.Ocr + SoftwareBitmap.
// All IIDs match the Windows SDK WinRT metadata.

static const IID kIID_IClosable = {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};
struct IClosableWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

static const IID kIID_IBuffer = {0x905a0fe0, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
struct IBufferWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Capacity(UINT32 *value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Length(UINT32 *value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Length(UINT32 value) = 0;
};

static const IID kIID_IBufferFactory = {0x71af914d, 0xc10f, 0x484b, {0xbc, 0x50, 0x14, 0xbc, 0x62, 0x3b, 0x3a, 0x27}};
struct IBufferFactoryWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Create(UINT32 capacity, IBufferWinRt **value) = 0;
};

static const IID kIID_IBufferByteAccess = {0x905a0fef, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
struct IBufferByteAccessWinRt : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Buffer(BYTE **value) = 0;
};

struct ISoftwareBitmapWinRt : IInspectable {};

static const IID kIID_ISoftwareBitmapStatics = {0xdf0385db, 0x672f, 0x4a9d, {0x80, 0x6e, 0xc2, 0x44, 0x2f, 0x34, 0x3e, 0x86}};
struct ISoftwareBitmapStaticsWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Copy(ISoftwareBitmapWinRt *source, ISoftwareBitmapWinRt **value) = 0;
    virtual HRESULT STDMETHODCALLTYPE Convert(ISoftwareBitmapWinRt *source, INT32 format, ISoftwareBitmapWinRt **value) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConvertWithAlpha(ISoftwareBitmapWinRt *source, INT32 format, INT32 alpha, ISoftwareBitmapWinRt **value) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCopyFromBuffer(IBufferWinRt *source, INT32 format, INT32 width, INT32 height, ISoftwareBitmapWinRt **value) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCopyWithAlphaFromBuffer(IBufferWinRt *source, INT32 format, INT32 width, INT32 height, INT32 alpha, ISoftwareBitmapWinRt **value) = 0;
};

static const IID kIID_ILanguage = {0xea79a752, 0xf7c2, 0x4265, {0xb1, 0xbd, 0xc4, 0xde, 0xc4, 0xe4, 0xf0, 0x80}};
struct ILanguageWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_LanguageTag(HSTRING *value) = 0;
};

static const IID kIID_ILanguageFactory = {0x9b0252ac, 0x0c27, 0x44f8, {0xb7, 0x92, 0x97, 0x93, 0xfb, 0x66, 0xc6, 0x3e}};
struct ILanguageFactoryWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE CreateLanguage(HSTRING languageTag, ILanguageWinRt **result) = 0;
};

template <typename T>
struct IVectorViewWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 index, T **item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *size) = 0;
    virtual HRESULT STDMETHODCALLTYPE IndexOf(T *value, UINT32 *index, boolean *found) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 startIndex, UINT32 capacity, T **value, UINT32 *actual) = 0;
};

struct IOcrWordWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_BoundingRect(WinRtRect *value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *value) = 0;
};

struct IOcrLineWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Words(IVectorViewWinRt<IOcrWordWinRt> **value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *value) = 0;
};

struct IOcrResultWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Lines(IVectorViewWinRt<IOcrLineWinRt> **value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_TextAngle(IInspectable **value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *value) = 0;
};

struct IAsyncOperationOcrResultWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IInspectable *handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IInspectable **handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(IOcrResultWinRt **results) = 0;
};

struct IOcrEngineWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RecognizeAsync(ISoftwareBitmapWinRt *bitmap, IAsyncOperationOcrResultWinRt **result) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RecognizerLanguage(ILanguageWinRt **value) = 0;
};

static const IID kIID_IOcrEngineStatics = {0x5bffa85a, 0x3384, 0x3540, {0x99, 0x40, 0x69, 0x91, 0x20, 0xd4, 0x28, 0xa8}};
struct IOcrEngineStaticsWinRt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_MaxImageDimension(UINT32 *value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AvailableRecognizerLanguages(IVectorViewWinRt<ILanguageWinRt> **value) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsLanguageSupported(ILanguageWinRt *language, boolean *result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromLanguage(ILanguageWinRt *language, IOcrEngineWinRt **result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromUserProfileLanguages(IOcrEngineWinRt **result) = 0;
};

} // namespace winrt_abi

namespace {
using namespace winrt_abi;

QString hresultHex(HRESULT hr) {
    return QStringLiteral("0x%1").arg(static_cast<quint32>(hr), 8, 16, QLatin1Char('0'));
}

template <typename T>
HRESULT queryInterface(IUnknown *src, REFIID iid, ComPtr<T> *out) {
    void *raw = nullptr;
    const HRESULT hr = src->QueryInterface(iid, &raw);
    if (SUCCEEDED(hr) && raw)
        out->attach(static_cast<T *>(raw));
    return hr;
}

template <typename T>
HRESULT getActivationFactory(const wchar_t *className, REFIID iid, ComPtr<T> *out) {
    const HString hclass(className);
    void *raw = nullptr;
    const HRESULT hr = CombaseApi::instance().roGetActivationFactory(hclass.get(), iid, &raw);
    if (SUCCEEDED(hr) && raw)
        out->attach(static_cast<T *>(raw));
    return hr;
}

void closeIfClosable(IInspectable *obj) {
    if (!obj)
        return;
    ComPtr<IClosableWinRt> closable;
    if (SUCCEEDED(queryInterface(obj, kIID_IClosable, &closable)) && closable)
        closable->Close();
}

ComPtr<IOcrEngineWinRt> createEngine(IOcrEngineStaticsWinRt *statics, const QString &preferredTag,
                                     QString *usedLanguage, QString *diagnostic) {
    ComPtr<IOcrEngineWinRt> engine;
    if (!preferredTag.isEmpty()) {
        ComPtr<ILanguageFactoryWinRt> langFactory;
        HRESULT hr = getActivationFactory(L"Windows.Globalization.Language", kIID_ILanguageFactory, &langFactory);
        if (FAILED(hr) || !langFactory) {
            if (diagnostic)
                *diagnostic = QStringLiteral("RoGetActivationFactory(Language) failed: ") + hresultHex(hr);
            return {};
        }
        ComPtr<ILanguageWinRt> lang;
        const HString tag(preferredTag);
        hr = langFactory->CreateLanguage(tag.get(), lang.put());
        if (FAILED(hr) || !lang) {
            if (diagnostic)
                *diagnostic = QStringLiteral("CreateLanguage(%1) failed: %2").arg(preferredTag, hresultHex(hr));
            return {};
        }
        boolean supported = 0;
        hr = statics->IsLanguageSupported(lang.get(), &supported);
        if (FAILED(hr) || !supported)
            return {};
        hr = statics->TryCreateFromLanguage(lang.get(), engine.put());
        if (FAILED(hr) || !engine)
            return {};
    } else {
        HRESULT hr = statics->TryCreateFromUserProfileLanguages(engine.put());
        if (FAILED(hr) || !engine) {
            // Fall back to the first available recognizer language if the user
            // profile languages do not include an installed OCR pack.
            ComPtr<IVectorViewWinRt<ILanguageWinRt>> langs;
            if (SUCCEEDED(statics->get_AvailableRecognizerLanguages(langs.put())) && langs) {
                UINT32 count = 0;
                if (SUCCEEDED(langs->get_Size(&count)) && count > 0) {
                    ComPtr<ILanguageWinRt> first;
                    if (SUCCEEDED(langs->GetAt(0, first.put())) && first)
                        statics->TryCreateFromLanguage(first.get(), engine.put());
                }
            }
        }
    }
    if (engine && usedLanguage) {
        ComPtr<ILanguageWinRt> recognizerLang;
        if (SUCCEEDED(engine->get_RecognizerLanguage(recognizerLang.put())) && recognizerLang) {
            HString tag;
            if (SUCCEEDED(recognizerLang->get_LanguageTag(tag.put())))
                *usedLanguage = tag.toQString();
        }
    }
    return engine;
}

ComPtr<ISoftwareBitmapWinRt> imageToSoftwareBitmap(const QImage &image,
                                                   IBufferFactoryWinRt *bufferFactory,
                                                   ISoftwareBitmapStaticsWinRt *bitmapStatics,
                                                   QString *diagnostic) {
    // QImage::Format_ARGB32 stores 0xAARRGGBB as [B, G, R, A] on little-endian Windows,
    // which matches BitmapPixelFormat::Bgra8 (87) directly.
    const QImage bgra = image.format() == QImage::Format_ARGB32
                            ? image
                            : image.convertToFormat(QImage::Format_ARGB32);
    const int width = bgra.width();
    const int height = bgra.height();
    const qint64 byteCount = qint64(width) * qint64(height) * 4;
    if (width <= 0 || height <= 0 || byteCount <= 0 || byteCount > 0x7fffffff) {
        if (diagnostic)
            *diagnostic = QStringLiteral("invalid band dimensions %1x%2").arg(width).arg(height);
        return {};
    }
    ComPtr<IBufferWinRt> buffer;
    HRESULT hr = bufferFactory->Create(static_cast<UINT32>(byteCount), buffer.put());
    if (FAILED(hr) || !buffer) {
        if (diagnostic)
            *diagnostic = QStringLiteral("IBufferFactory::Create failed: ") + hresultHex(hr);
        return {};
    }
    hr = buffer->put_Length(static_cast<UINT32>(byteCount));
    if (FAILED(hr)) {
        if (diagnostic)
            *diagnostic = QStringLiteral("IBuffer::put_Length failed: ") + hresultHex(hr);
        return {};
    }
    ComPtr<IBufferByteAccessWinRt> byteAccess;
    hr = queryInterface(buffer.get(), kIID_IBufferByteAccess, &byteAccess);
    if (FAILED(hr) || !byteAccess) {
        if (diagnostic)
            *diagnostic = QStringLiteral("QueryInterface(IBufferByteAccess) failed: ") + hresultHex(hr);
        return {};
    }
    BYTE *dest = nullptr;
    hr = byteAccess->Buffer(&dest);
    if (FAILED(hr) || !dest) {
        if (diagnostic)
            *diagnostic = QStringLiteral("IBufferByteAccess::Buffer failed: ") + hresultHex(hr);
        return {};
    }
    const size_t rowBytes = static_cast<size_t>(width) * 4;
    for (int y = 0; y < height; ++y)
        std::memcpy(dest + static_cast<size_t>(y) * rowBytes, bgra.constScanLine(y), rowBytes);

    constexpr INT32 kBitmapPixelFormatBgra8 = 87;
    constexpr INT32 kBitmapAlphaModeIgnore = 2;
    ComPtr<ISoftwareBitmapWinRt> bitmap;
    hr = bitmapStatics->CreateCopyWithAlphaFromBuffer(buffer.get(), kBitmapPixelFormatBgra8,
                                                      width, height, kBitmapAlphaModeIgnore,
                                                      bitmap.put());
    if (FAILED(hr) || !bitmap) {
        if (diagnostic)
            *diagnostic = QStringLiteral("CreateCopyWithAlphaFromBuffer failed: ") + hresultHex(hr);
        return {};
    }
    return bitmap;
}

bool waitForAsync(IInspectable *op, int timeoutMs, QString *diagnostic) {
    static const IID kIID_IAsyncInfo = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
    ComPtr<IAsyncInfo> info;
    HRESULT hr = queryInterface(op, kIID_IAsyncInfo, &info);
    if (FAILED(hr) || !info) {
        if (diagnostic)
            *diagnostic = QStringLiteral("QueryInterface(IAsyncInfo) failed: ") + hresultHex(hr);
        return false;
    }
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
    AsyncStatus status = AsyncStatus::Started;
    for (;;) {
        hr = info->get_Status(&status);
        if (FAILED(hr)) {
            if (diagnostic)
                *diagnostic = QStringLiteral("IAsyncInfo::get_Status failed: ") + hresultHex(hr);
            return false;
        }
        if (status == AsyncStatus::Completed)
            return true;
        if (status == AsyncStatus::Error) {
            HRESULT errCode = E_FAIL;
            info->get_ErrorCode(&errCode);
            if (diagnostic)
                *diagnostic = QStringLiteral("RecognizeAsync failed: ") + hresultHex(errCode);
            return false;
        }
        if (status == AsyncStatus::Canceled) {
            if (diagnostic)
                *diagnostic = QStringLiteral("RecognizeAsync was canceled");
            return false;
        }
        if (GetTickCount64() >= deadline) {
            info->Cancel();
            if (diagnostic)
                *diagnostic = QStringLiteral("RecognizeAsync timed out");
            return false;
        }
        Sleep(5);
    }
}

} // namespace

QStringList winrtOcrLanguageTags() {
    RoInitGuard ro;
    if (!ro.ok())
        return {};
    ComPtr<IOcrEngineStaticsWinRt> statics;
    if (FAILED(getActivationFactory(L"Windows.Media.Ocr.OcrEngine", kIID_IOcrEngineStatics, &statics)) || !statics)
        return {};
    ComPtr<IVectorViewWinRt<ILanguageWinRt>> languages;
    if (FAILED(statics->get_AvailableRecognizerLanguages(languages.put())) || !languages)
        return {};
    UINT32 count = 0;
    if (FAILED(languages->get_Size(&count)))
        return {};
    QStringList tags;
    tags.reserve(static_cast<int>(count));
    for (UINT32 i = 0; i < count; ++i) {
        ComPtr<ILanguageWinRt> lang;
        if (FAILED(languages->GetAt(i, lang.put())) || !lang)
            continue;
        HString tag;
        if (SUCCEEDED(lang->get_LanguageTag(tag.put()))) {
            const QString value = tag.toQString();
            if (!value.isEmpty())
                tags.append(value);
        }
    }
    return tags;
}

WinRtOcrOutcome winrtOcrRecognize(const QImage &preparedImage, const QString &preferredTag) {
    WinRtOcrOutcome outcome;
    if (preparedImage.isNull()) {
        outcome.diagnostic = QStringLiteral("null image");
        return outcome;
    }
    RoInitGuard ro;
    if (!ro.ok()) {
        outcome.diagnostic = QStringLiteral("RoInitialize failed");
        return outcome;
    }

    ComPtr<IOcrEngineStaticsWinRt> ocrStatics;
    HRESULT hr = getActivationFactory(L"Windows.Media.Ocr.OcrEngine", kIID_IOcrEngineStatics, &ocrStatics);
    if (FAILED(hr) || !ocrStatics) {
        outcome.diagnostic = QStringLiteral("RoGetActivationFactory(OcrEngine) failed: ") + hresultHex(hr);
        return outcome;
    }

    ComPtr<IOcrEngineWinRt> engine = createEngine(ocrStatics.get(), preferredTag,
                                                  &outcome.language, &outcome.diagnostic);
    if (!engine) {
        if (outcome.diagnostic.isEmpty()) {
            outcome.noEngine = true;
            outcome.diagnostic = QStringLiteral("no installed OCR language for ") +
                                 (preferredTag.isEmpty() ? QStringLiteral("system profile") : preferredTag);
        }
        return outcome;
    }

    ComPtr<IBufferFactoryWinRt> bufferFactory;
    hr = getActivationFactory(L"Windows.Storage.Streams.Buffer", kIID_IBufferFactory, &bufferFactory);
    if (FAILED(hr) || !bufferFactory) {
        outcome.diagnostic = QStringLiteral("RoGetActivationFactory(Buffer) failed: ") + hresultHex(hr);
        return outcome;
    }

    ComPtr<ISoftwareBitmapStaticsWinRt> bitmapStatics;
    hr = getActivationFactory(L"Windows.Graphics.Imaging.SoftwareBitmap", kIID_ISoftwareBitmapStatics, &bitmapStatics);
    if (FAILED(hr) || !bitmapStatics) {
        outcome.diagnostic = QStringLiteral("RoGetActivationFactory(SoftwareBitmap) failed: ") + hresultHex(hr);
        return outcome;
    }

    UINT32 engineMaxDim = static_cast<UINT32>(ocrMaxImageDimension());
    if (FAILED(ocrStatics->get_MaxImageDimension(&engineMaxDim)) || engineMaxDim == 0)
        engineMaxDim = static_cast<UINT32>(ocrMaxImageDimension());
    const int maxDim = std::min(ocrMaxImageDimension(), static_cast<int>(engineMaxDim));
    const QVector<QRect> bands = ocrBands(preparedImage.size(), maxDim);
    const QSize fullSize = preparedImage.size();

    for (const QRect &band : bands) {
        const QImage slice = bands.size() == 1 ? preparedImage : preparedImage.copy(band);
        ComPtr<ISoftwareBitmapWinRt> bitmap =
            imageToSoftwareBitmap(slice, bufferFactory.get(), bitmapStatics.get(), &outcome.diagnostic);
        if (!bitmap)
            return outcome;

        ComPtr<IAsyncOperationOcrResultWinRt> op;
        hr = engine->RecognizeAsync(bitmap.get(), op.put());
        if (FAILED(hr) || !op) {
            closeIfClosable(bitmap.get());
            outcome.diagnostic = QStringLiteral("IOcrEngine::RecognizeAsync failed: ") + hresultHex(hr);
            return outcome;
        }
        if (!waitForAsync(op.get(), 60000, &outcome.diagnostic)) {
            closeIfClosable(bitmap.get());
            return outcome;
        }
        ComPtr<IOcrResultWinRt> ocrResult;
        hr = op->GetResults(ocrResult.put());
        closeIfClosable(bitmap.get());
        if (FAILED(hr) || !ocrResult) {
            outcome.diagnostic = QStringLiteral("GetResults failed: ") + hresultHex(hr);
            return outcome;
        }

        ComPtr<IVectorViewWinRt<IOcrLineWinRt>> linesView;
        hr = ocrResult->get_Lines(linesView.put());
        if (FAILED(hr) || !linesView)
            continue;
        UINT32 lineCount = 0;
        if (FAILED(linesView->get_Size(&lineCount)))
            continue;
        for (UINT32 li = 0; li < lineCount; ++li) {
            ComPtr<IOcrLineWinRt> line;
            if (FAILED(linesView->GetAt(li, line.put())) || !line)
                continue;
            QVector<OcrLine> words;
            QRectF unionRect;
            ComPtr<IVectorViewWinRt<IOcrWordWinRt>> wordsView;
            if (SUCCEEDED(line->get_Words(wordsView.put())) && wordsView) {
                UINT32 wordCount = 0;
                if (SUCCEEDED(wordsView->get_Size(&wordCount))) {
                    words.reserve(static_cast<int>(wordCount));
                    for (UINT32 wi = 0; wi < wordCount; ++wi) {
                        ComPtr<IOcrWordWinRt> word;
                        if (FAILED(wordsView->GetAt(wi, word.put())) || !word)
                            continue;
                        HString wordText;
                        WinRtRect rect{};
                        if (FAILED(word->get_Text(wordText.put())) || FAILED(word->get_BoundingRect(&rect)))
                            continue;
                        const QRectF box(rect.x, rect.y, rect.width, rect.height);
                        unionRect = unionRect.isNull() ? box : unionRect.united(box);
                        words.append({wordText.toQString(), box});
                    }
                }
            }
            QString text = words.isEmpty() ? QString{} : joinOcrWords(words);
            if (text.isEmpty()) {
                HString fallbackText;
                if (SUCCEEDED(line->get_Text(fallbackText.put())))
                    text = fallbackText.toQString();
            }
            if (text.isEmpty())
                continue;
            outcome.lines.append({text, ocrBandBoxToImage(unionRect, band, fullSize)});
        }
    }

    outcome.ok = true;
    return outcome;
}

} // namespace h2d
