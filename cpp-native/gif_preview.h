#pragma once
#include "fs_ops.h"

namespace fd {

// Owned by the preview worker. Keep only the composited screen, an optional
// restore buffer and the current frame, regardless of animation length.
class GifPreview {
    HANDLE file = INVALID_HANDLE_VALUE;
    ComPtr<IWICBitmapDecoder> decoder;
    UINT count = 0, index = 0, width = 0, height = 0, w = 0, h = 0;
    UINT disposal = 0;
    WICRect previous{};
    std::vector<uint8_t> canvas, saved;

    static UINT Number(IWICMetadataQueryReader* reader, LPCWSTR key, UINT fallback = 0) {
        PROPVARIANT v{};
        if (!reader || FAILED(reader->GetMetadataByName(key, &v))) return fallback;
        UINT value = v.vt == VT_UI2 ? v.uiVal : v.vt == VT_UI1 ? v.bVal : fallback;
        PropVariantClear(&v);
        return value;
    }

public:
    GifPreview() = default;
    GifPreview(const GifPreview&) = delete;
    GifPreview& operator=(const GifPreview&) = delete;
    ~GifPreview() {
        decoder.Reset();
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }

    bool Open(IWICImagingFactory* wic, const std::wstring& path) {
        file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE ||
            FAILED(wic->CreateDecoderFromFileHandle((ULONG_PTR)file, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrameCount(&count)) || !count) return false;
        ComPtr<IWICMetadataQueryReader> info;
        if (FAILED(decoder->GetMetadataQueryReader(&info))) return false;
        width = Number(info.Get(), L"/logscrdesc/Width");
        height = Number(info.Get(), L"/logscrdesc/Height");
        if (!width || !height) return false;
        const UINT edge = std::max({width, height, 1024u});
        w = std::max(1u, width * 1024 / edge);
        h = std::max(1u, height * 1024 / edge);
        canvas.resize(w * h * 4);
        return true;
    }

    bool Next(IWICImagingFactory* wic, DecodedImage& out, UINT& delay) {
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(index, &frame))) return false;
        UINT fw = 0, fh = 0;
        if (FAILED(frame->GetSize(&fw, &fh)) || !fw || !fh || (uint64_t)fw * fh > 80000000) return false;
        ComPtr<IWICMetadataQueryReader> info;
        frame->GetMetadataQueryReader(&info);
        UINT left = Number(info.Get(), L"/imgdesc/Left");
        UINT top = Number(info.Get(), L"/imgdesc/Top");
        if (left >= width || top >= height) return false;
        if (index == 0) std::fill(canvas.begin(), canvas.end(), 0);
        else if (disposal == 3) canvas.swap(saved);
        else if (disposal == 2) {
            for (int y = 0; y < previous.Height; ++y)
                memset(canvas.data() + ((previous.Y + y) * w + previous.X) * 4, 0, previous.Width * 4);
        }

        disposal = Number(info.Get(), L"/grctlext/Disposal");
        if (disposal == 3) saved = canvas;
        UINT x0 = left * w / width, y0 = top * h / height;
        UINT x1 = std::max(x0 + 1, std::min(left + fw, width) * w / width);
        UINT y1 = std::max(y0 + 1, std::min(top + fh, height) * h / height);
        UINT dw = x1 - x0, dh = y1 - y0;
        previous = {(INT)x0, (INT)y0, (INT)dw, (INT)dh};
        DecodedImage patch;
        if (!CopyScaledPixels(wic, frame.Get(), fw, fh, std::max(dw, dh), 1, patch)) return false;
        for (UINT y = 0; y < dh; ++y) {
            auto dst = canvas.data() + ((y0 + y) * w + x0) * 4;
            auto row = patch.bgra.data() + (y * patch.height / dh) * patch.width * 4;
            for (UINT x = 0; x < dw; ++x, dst += 4) {
                const auto src = row + (x * patch.width / dw) * 4;
                if (src[3] == 255) memcpy(dst, src, 4);
                else if (src[3]) for (int c = 0; c < 4; ++c)
                    dst[c] = (uint8_t)(src[c] + (dst[c] * (255 - src[3]) + 127) / 255);
            }
        }
        out.width = w; out.height = h;
        out.origW = width; out.origH = height;
        out.bgra = canvas;
        UINT ticks = Number(info.Get(), L"/grctlext/Delay");
        delay = count > 1 ? (ticks < 2 ? 100 : ticks * 10) : 0;
        index = (index + 1) % count;
        return true;
    }
};

} // namespace fd
