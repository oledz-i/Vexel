#include "image.h"
#include "fsutil.h"

#include <wincodec.h>

namespace vexel {

static IWICImagingFactory *wic() {
    static ComPtr<IWICImagingFactory> factory;
    static std::once_flag once;
    std::call_once(once, [] {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    });
    return factory.Get();
}

bool decode_image(const uint8_t *data, size_t size, Image &out, int max_dim) {
    IWICImagingFactory *f = wic();
    if (!f || !data || size == 0)
        return false;
    ComPtr<IWICStream> stream;
    if (FAILED(f->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory((BYTE *)data, (DWORD)size)))
        return false;
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(f->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)))
        return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame)))
        return false;
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (w == 0 || h == 0)
        return false;

    ComPtr<IWICBitmapSource> src = frame;
    if (max_dim > 0 && ((int)w > max_dim || (int)h > max_dim)) {
        float s = (float)max_dim / (float)std::max(w, h);
        UINT nw = std::max<UINT>(1, (UINT)(w * s)), nh = std::max<UINT>(1, (UINT)(h * s));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(f->CreateBitmapScaler(&scaler)) && SUCCEEDED(scaler->Initialize(frame.Get(), nw, nh, WICBitmapInterpolationModeFant))) {
            src = scaler;
            w = nw;
            h = nh;
        }
    }
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(f->CreateFormatConverter(&conv)))
        return false;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return false;
    out.width = (int)w;
    out.height = (int)h;
    out.rgba.resize((size_t)w * h * 4);
    return SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)out.rgba.size(), out.rgba.data()));
}

bool load_image_file(const std::wstring &path, Image &out, int max_dim) {
    std::vector<uint8_t> d;
    if (!fsx::read_file(path, d) || d.empty())
        return false;
    return decode_image(d.data(), d.size(), out, max_dim);
}

bool save_png(const std::wstring &path, const Image &img) {
    IWICImagingFactory *f = wic();
    if (!f || !img.valid())
        return false;
    ComPtr<IStream> mem;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &mem)))
        return false;
    ComPtr<IWICBitmapEncoder> enc;
    if (FAILED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || FAILED(enc->Initialize(mem.Get(), WICBitmapEncoderNoCache)))
        return false;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    if (FAILED(enc->CreateNewFrame(&frame, &props)) || FAILED(frame->Initialize(props.Get())))
        return false;
    frame->SetSize(img.width, img.height);
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppRGBA;
    frame->SetPixelFormat(&fmt);
    if (fmt != GUID_WICPixelFormat32bppRGBA) {
        // Encoder wants another layout (BGRA): swap channels
        std::vector<uint8_t> bgra = img.rgba;
        for (size_t i = 0; i < bgra.size(); i += 4)
            std::swap(bgra[i], bgra[i + 2]);
        frame->WritePixels(img.height, img.width * 4, (UINT)bgra.size(), bgra.data());
    } else {
        frame->WritePixels(img.height, img.width * 4, (UINT)img.rgba.size(), (BYTE *)img.rgba.data());
    }
    frame->Commit();
    enc->Commit();
    STATSTG st{};
    mem->Stat(&st, STATFLAG_NONAME);
    LARGE_INTEGER zero{};
    mem->Seek(zero, STREAM_SEEK_SET, nullptr);
    std::vector<uint8_t> bytes((size_t)st.cbSize.QuadPart);
    ULONG got = 0;
    mem->Read(bytes.data(), (ULONG)bytes.size(), &got);
    return fsx::write_file(path, bytes.data(), got);
}

} // namespace vexel
