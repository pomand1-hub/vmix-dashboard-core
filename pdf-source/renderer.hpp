// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace deck {
using winrt::Windows::Data::Pdf::PdfDocument;
struct Frame {
    unsigned width{}, height{};
    std::vector<uint8_t> pixels;
};

inline PdfDocument open(const std::string &path)
{
    auto file = winrt::Windows::Storage::StorageFile::GetFileFromPathAsync(winrt::to_hstring(path)).get();
    auto doc = PdfDocument::LoadFromFileAsync(file).get();
    if (!doc.PageCount()) throw std::runtime_error("Empty PDF");
    return doc;
}

inline Frame render(PdfDocument const &doc, int pageNo, unsigned width)
{
    using namespace winrt::Windows::Graphics::Imaging;
    auto page = doc.GetPage(pageNo - 1);
    auto size = page.Size();
    if (!(size.Width > 0 && size.Height > 0)) throw std::runtime_error("Bad page size");
    unsigned height = width * 9 / 16;
    double scale = std::min(width / double(size.Width), height / double(size.Height));
    auto w = std::clamp((unsigned)std::lround(size.Width * scale), 1u, width);
    auto h = std::clamp((unsigned)std::lround(size.Height * scale), 1u, height);
    winrt::Windows::Storage::Streams::InMemoryRandomAccessStream stream;
    winrt::Windows::Data::Pdf::PdfPageRenderOptions options;
    options.DestinationWidth(w);
    options.DestinationHeight(h);
    page.RenderToStreamAsync(stream, options).get();
    page.Close();
    stream.Seek(0);
    auto decoder = BitmapDecoder::CreateAsync(stream).get();
    auto raw = decoder.GetPixelDataAsync(BitmapPixelFormat::Bgra8, BitmapAlphaMode::Ignore,
        BitmapTransform{}, ExifOrientationMode::IgnoreExifOrientation,
        ColorManagementMode::DoNotColorManage).get().DetachPixelData();
    w = decoder.PixelWidth();
    h = decoder.PixelHeight();
    if (!w || !h || w > width || h > height || raw.size() != 4ull*w*h)
        throw std::runtime_error("Unexpected PDF bitmap");
    Frame frame{width, height, std::vector<uint8_t>(4ull * width * height, 0)};
    for (unsigned y = 0; y < h; ++y) {
        auto out = frame.pixels.data() + 4ull * (((height-h)/2 + y)*width + (width-w)/2);
        std::memcpy(out, raw.data() + 4ull*y*w, w*4);
        for (unsigned x = 0; x < w; ++x) out[4*x+3] = 255;
    }
    return frame;
}
} // namespace deck
