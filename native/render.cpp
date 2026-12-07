#include "platform.h"
#include <d2d1_3.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <delayimp.h>
#include <d3d11.h>
#include <dcomp.h>
#include <wincodec.h>
#include <shlwapi.h>
#include <map>
#include <fstream>
#include <cmath>
#include <filesystem>
#include <future>
using namespace D2D1;
static ComPtr<ID2D1Factory1> factory;
static ComPtr<IWICImagingFactory> wic;
static ComPtr<IDWriteFactory> dw;
static ComPtr<ID2D1DeviceContext> dc;
static ComPtr<ID2D1LinearGradientBrush> glassWash;
static ComPtr<ID2D1RadialGradientBrush> liftShadow;
static ComPtr<IDXGISwapChain1> swapchain;
static ComPtr<ID2D1Bitmap1> frameTarget;
static ComPtr<IDCompositionDevice> comp;
static ComPtr<IDCompositionTarget> ct;
static ComPtr<IDCompositionVisual> visual;
static ComPtr<IDCompositionEffectGroup> opacity;
static constexpr float appSize = 36, hoverScale = 1.16f;
static constexpr unsigned appRasterSize = 42; // One cached bitmap for the entire hover curve.
using ImageKey = std::pair<Str, UINT>;
struct DisplayIcon {
  ComPtr<ID2D1Bitmap> bitmap;
  ULONGLONG expires = 0;
};
static std::map<ImageKey, DisplayIcon> images;
static ULONGLONG nextIconRefresh = ULLONG_MAX;
struct IconPixels {
  std::vector<BYTE> data;
  UINT width, height;
  ULONGLONG expires;
};
static std::map<ImageKey, IconPixels> thumbnails;
static size_t thumbnailBytes = 0;
static ComPtr<IDWriteTextFormat> normal, captionFont;
static bool imaging() {
  if (!factory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())))
    return false;
  if (!wic && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&wic))))
    return false;
  return true;
}
static bool text_formats() {
  if (!dw && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory),
                                        (IUnknown **)dw.GetAddressOf())))
    return false;
  auto font = [](float size, DWRITE_FONT_WEIGHT weight, ComPtr<IDWriteTextFormat> &fmt) {
    if (fmt)
      return true;
    if (FAILED(dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                    DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &fmt)))
      return false;
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    ComPtr<IDWriteInlineObject> ellipsis;
    dw->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsis);
    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER};
    fmt->SetTrimming(&trim, ellipsis.Get());
    return true;
  };
  return font(14, DWRITE_FONT_WEIGHT_SEMI_BOLD, normal) &&
         font(12, DWRITE_FONT_WEIGHT_NORMAL, captionFont);
}
void reset_renderer() {
  if (ct && comp) {
    ct->SetRoot(nullptr);
    comp->Commit();
    comp->WaitForCommitCompletion();
  }
  images.clear();
  nextIconRefresh = ULLONG_MAX;
  if (dc)
    dc->SetTarget(nullptr);
  frameTarget.Reset();
  glassWash.Reset();
  liftShadow.Reset();
  if (dc) {
    ComPtr<ID2D1Device> device;
    dc->GetDevice(&device);
    device->ClearResources(0);
  }
  if (swapchain) {
    ComPtr<IDXGIDevice3> device;
    if (SUCCEEDED(swapchain->GetDevice(IID_PPV_ARGS(&device))))
      device->Trim();
  }
  visual.Reset();
  opacity.Reset();
  ct.Reset();
  comp.Reset();
  swapchain.Reset();
  dc.Reset();
  normal.Reset();
  captionFont.Reset();
  dw.Reset();
  wic.Reset();
  factory.Reset();
}
void release_idle_graphics() {
  reset_renderer();
  // Call only from the idle UI thread, after render and icon writers have returned.
  for (auto dll : {"DWrite.dll", "dcomp.dll", "d2d1.dll", "d3d11.dll"})
    __FUnloadDelayLoadedDLL2(dll);
}
static ComPtr<ID3D11Device> create_gpu() {
  ComPtr<ID3D11Device> d3;
  HRESULT hr =
      D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                        nullptr, 0, D3D11_SDK_VERSION, &d3, nullptr, nullptr);
  if (FAILED(hr))
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                      nullptr, 0, D3D11_SDK_VERSION, &d3, nullptr, nullptr);
  return d3;
}
static ComPtr<IWICBitmapSource> image_source(const Str &path, bool file, bool &retry);
static UINT physical_size(float dips) { return std::clamp<UINT>(lround(dips * ui.scale), 1, 256); }
static const IconPixels *thumbnail(const ImageKey &key, bool file) {
  auto found = thumbnails.find(key);
  auto now = GetTickCount64();
  if (found != thumbnails.end()) {
    if (now < found->second.expires)
      return &found->second;
    thumbnailBytes -= found->second.data.size();
    thumbnails.erase(found);
  }
  bool retry = false;
  auto src = image_source(key.first, file, retry);
  UINT w = 0, h = 0;
  ComPtr<IWICFormatConverter> cv;
  if (!src || FAILED(src->GetSize(&w, &h)) || !w || !h ||
      FAILED(wic->CreateFormatConverter(&cv)) ||
      FAILED(cv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                            nullptr, 0, WICBitmapPaletteTypeCustom)))
    return nullptr;
  double scale = double(key.second) / std::max(w, h);
  UINT width = std::max(1L, lround(w * scale)), height = std::max(1L, lround(h * scale));
  ComPtr<IWICBitmapScaler> scaler;
  if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
      FAILED(scaler->Initialize(cv.Get(), width, height, WICBitmapInterpolationModeFant)))
    return nullptr;
  IconPixels pixels{{}, width, height, now + (retry ? 5000 : 60000)};
  pixels.data.resize(width * height * 4);
  if (FAILED(scaler->CopyPixels(nullptr, width * 4, UINT(pixels.data.size()), pixels.data.data())))
    return nullptr;
  // Only retain small, display-sized pixels when the hidden window releases its graphics device.
  if (thumbnailBytes + pixels.data.size() > 1024 * 1024) {
    thumbnails.clear();
    thumbnailBytes = 0;
  }
  thumbnailBytes += pixels.data.size();
  return &thumbnails.emplace(key, std::move(pixels)).first->second;
}
static bool device() {
  if (dc && swapchain)
    return true;
  if (!imaging())
    return false;
  // The driver needs no HWND. Keep Shell extensions and WIC objects on their original STA.
  auto gpu = std::async(create_gpu);
  auto load = [&](const Str &path, UINT size) {
    if (!path.empty())
      thumbnail({path, physical_size(size)}, false);
  };
  for (const auto &cell : ui.cells) {
    if (get(L"kind", cell.index) == L"subgroup") {
      for (int child = 0; child < 4; ++child)
        load(get(L"target", cell.index, child), 14);
    } else
      load(get(L"target", cell.index), appRasterSize);
  }
  if (!text_formats())
    return false;
  auto d3 = gpu.get();
  ComPtr<IDXGIDevice> dx;
  ComPtr<ID2D1Device> d2;
  ComPtr<IDXGIAdapter> a;
  ComPtr<IDXGIFactory2> f;
  if (!d3 || FAILED(d3.As(&dx)) || FAILED(factory->CreateDevice(dx.Get(), &d2)) ||
      FAILED(d2->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc)) ||
      FAILED(dx->GetAdapter(&a)) || FAILED(a->GetParent(IID_PPV_ARGS(&f))))
    return false;
  RECT r{};
  GetClientRect(ui.hwnd, &r);
  DXGI_SWAP_CHAIN_DESC1 desc{};
  desc.Width = std::max(1L, r.right);
  desc.Height = std::max(1L, r.bottom);
  desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  desc.BufferCount = 2;
  desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
  desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
  if (FAILED(f->CreateSwapChainForComposition(d3.Get(), &desc, nullptr, &swapchain)) ||
      FAILED(DCompositionCreateDevice(dx.Get(), IID_PPV_ARGS(&comp))) ||
      FAILED(comp->CreateTargetForHwnd(ui.hwnd, TRUE, &ct)) || FAILED(comp->CreateVisual(&visual)) ||
      FAILED(visual->SetContent(swapchain.Get())) || FAILED(comp->CreateEffectGroup(&opacity)) ||
      FAILED(visual->SetEffect(opacity.Get())) || FAILED(ct->SetRoot(visual.Get())) ||
      FAILED(comp->Commit())) {
    reset_renderer();
    return false;
  }
  return true;
}
void resize_renderer() {
  if (!swapchain)
    return;
  RECT r{};
  GetClientRect(ui.hwnd, &r);
  DXGI_SWAP_CHAIN_DESC1 desc{};
  if (SUCCEEDED(swapchain->GetDesc1(&desc)) && desc.Width == (UINT)r.right &&
      desc.Height == (UINT)r.bottom)
    return;
  dc->SetTarget(nullptr);
  frameTarget.Reset();
  if (r.right && r.bottom &&
      FAILED(swapchain->ResizeBuffers(0, r.right, r.bottom, DXGI_FORMAT_UNKNOWN, 0)))
    reset_renderer();
}
static D2D1_RECT_F rect(Box r) { return RectF(r.x, r.y, r.x + r.w, r.y + r.h); }
static void fill(ID2D1RenderTarget *t, Box r, float radius, unsigned rgb, float alpha = 1) {
  ComPtr<ID2D1SolidColorBrush> b;
  if (SUCCEEDED(t->CreateSolidColorBrush(ColorF(rgb, alpha), &b)))
    t->FillRoundedRectangle(RoundedRect(rect(r), radius, radius), b.Get());
}
// Sample the old curve on pointer changes, so crossing several cells can reverse a lift in flight.
static std::map<int, float> liftOrigins;
static float hover_lift(int index, ULONGLONG now) {
  float to = index == ui.hover ? 1.f : 0.f;
  if (!ui.hoverChanged || !ui.animations)
    return to;
  float remaining = 1.f - std::min(1.f, (now - ui.hoverChanged) / 140.f);
  auto previous = liftOrigins.find(index);
  float from = previous == liftOrigins.end() ? 0.f : previous->second;
  return to + (from - to) * remaining * remaining * remaining;
}
void reset_hover() {
  ui.hover = -1;
  ui.hoverChanged = 0;
  liftOrigins.clear();
}
void set_hovered_item(int index) {
  if (index == ui.hover)
    return;
  auto now = GetTickCount64();
  std::map<int, float> sampled;
  for (const auto &cell : ui.cells) {
    float lift = hover_lift(cell.index, now);
    if (lift > 0)
      sampled.emplace(cell.index, lift);
  }
  liftOrigins.swap(sampled);
  ui.hover = index;
  ui.hoverChanged = ui.animations ? now : 0;
  InvalidateRect(ui.hwnd, nullptr, FALSE);
}
static void paint_glass() {
  // The compositor supplies the live blur; this brush only tints the surface.
  int opacityByte = num(L"opacity");
  static int lastOpacity = -1;
  static bool lastDark = false;
  if (!glassWash || lastOpacity != opacityByte || lastDark != ui.dark) {
    float tint = opacityByte / 255.f;
    D2D1_GRADIENT_STOP stops[] = {
        {0, ColorF(ui.dark ? 0x48575f : 0xffffff, tint + (1 - tint) * .34f)},
        {1, ColorF(ui.dark ? 0x192b31 : 0xdbebec, tint)}};
    ComPtr<ID2D1GradientStopCollection> colors;
    if (FAILED(dc->CreateGradientStopCollection(stops, 2, &colors)) ||
        FAILED(dc->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(), Point2F(1, 1)),
                                              colors.Get(), glassWash.ReleaseAndGetAddressOf())))
      return;
    lastOpacity = opacityByte;
    lastDark = ui.dark;
  }
  glassWash->SetEndPoint(Point2F(ui.width * .5f, ui.height));
  // DWM clips both the acrylic and the surface wash to the same antialiased window edge.
  dc->FillRectangle(RectF(0, 0, ui.width, ui.height), glassWash.Get());
}
static void paint_lift_shadow(float x, float y, float lift) {
  if (!liftShadow) {
    D2D1_GRADIENT_STOP stops[] = {{0, ColorF(0x15232e, .30f)}, {.5f, ColorF(0x15232e, .13f)},
                                  {1, ColorF(0x15232e, 0.f)}};
    ComPtr<ID2D1GradientStopCollection> colors;
    if (FAILED(dc->CreateGradientStopCollection(stops, ARRAYSIZE(stops), &colors)) ||
        FAILED(dc->CreateRadialGradientBrush(
            RadialGradientBrushProperties(Point2F(), Point2F(), 23, 6), colors.Get(), &liftShadow)))
      return;
  }
  auto center = Point2F(x, y);
  liftShadow->SetCenter(center);
  liftShadow->SetOpacity(lift);
  dc->FillEllipse(Ellipse(center, 23, 6), liftShadow.Get());
}
static void label(Str s, Box r, unsigned rgb, bool centered = true, bool strong = false) {
  auto fmt = strong ? normal : captionFont;
  fmt->SetTextAlignment(centered ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
  ComPtr<ID2D1SolidColorBrush> b;
  if (SUCCEEDED(dc->CreateSolidColorBrush(ColorF(rgb), &b)))
    dc->DrawTextW(s.c_str(), (UINT)s.size(), fmt.Get(), rect(r), b.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
static std::vector<BYTE> png_bytes(IWICBitmapSource *source) {
  ComPtr<IStream> stream;
  ComPtr<IWICBitmapEncoder> encoder;
  ComPtr<IWICBitmapFrameEncode> frame;
  if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
      FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
      FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
      FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
      FAILED(frame->WriteSource(source, nullptr)) || FAILED(frame->Commit()) || FAILED(encoder->Commit()))
    return {};
  STATSTG stat{};
  if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > 1024 * 1024 ||
      FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr)))
    return {};
  std::vector<BYTE> data(stat.cbSize.LowPart);
  ULONG read = 0;
  if (FAILED(stream->Read(data.data(), stat.cbSize.LowPart, &read)) || read != data.size())
    return {};
  return data;
}
static void save_verified_icon(const Str &file, IWICBitmapSource *source) {
  namespace fs = std::filesystem;
  auto data = png_bytes(source);
  if (data.empty())
    return;
  std::error_code ec;
  fs::path path(file);
  if (fs::file_size(path, ec) == data.size()) {
    std::ifstream input(path, std::ios::binary);
    std::vector<BYTE> previous(data.size());
    if (input.read(reinterpret_cast<char *>(previous.data()), previous.size()) && previous == data)
      return;
  }
  fs::create_directories(path.parent_path(), ec);
  if (ec)
    return;
  const Str temp = file + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
  std::ofstream out(fs::path(temp), std::ios::binary);
  out.write(reinterpret_cast<const char *>(data.data()), data.size());
  out.close();
  if (!out.good() || !MoveFileExW(temp.c_str(), file.c_str(),
                                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    DeleteFileW(temp.c_str());
}
// Force decoding before accepting an icon, including cache entries truncated after their PNG header.
static ComPtr<IWICBitmap> verified_pixels(IWICBitmapSource *source) {
  UINT w = 0, h = 0;
  ComPtr<IWICFormatConverter> cv;
  if (!source || FAILED(source->GetSize(&w, &h)) || !w || !h || w > 256 || h > 256 ||
      FAILED(wic->CreateFormatConverter(&cv)) ||
      FAILED(cv->Initialize(source, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                            nullptr, 0, WICBitmapPaletteTypeCustom)))
    return {};
  std::vector<BYTE> pixels(w * h * 4);
  if (FAILED(cv->CopyPixels(nullptr, w * 4, UINT(pixels.size()), pixels.data())))
    return {};
  for (size_t i = 3; i < pixels.size(); i += 4)
    if (pixels[i]) {
      ComPtr<IWICBitmap> bitmap;
      wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppPBGRA, w * 4,
                                  UINT(pixels.size()), pixels.data(), &bitmap);
      return bitmap;
    }
  return {};
}
static ComPtr<IWICBitmapSource> image_source(const Str &path, bool file, bool &retry) {
  ComPtr<IWICBitmapSource> src;
  if (path.empty())
    return src;
  if (file) {
    ComPtr<IWICBitmapDecoder> dec;
    UINT count = 0, best = 0;
    if (SUCCEEDED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                 WICDecodeMetadataCacheOnLoad, &dec)) &&
        SUCCEEDED(dec->GetFrameCount(&count))) {
      for (UINT i = 0; i < count; i++) {
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT width = 0, height = 0;
        if (SUCCEEDED(dec->GetFrame(i, &frame)) && SUCCEEDED(frame->GetSize(&width, &height)) &&
            std::min(width, height) > best) {
          best = std::min(width, height);
          frame.As(&src);
          if (best >= 256)
            break;
        }
      }
    }
  } else {
    bool desktop = false;
    HICON icon = resource_icon(path, 256, desktop);
    if (icon) {
      ComPtr<IWICBitmap> bitmap;
      wic->CreateBitmapFromHICON(icon, &bitmap);
      DestroyIcon(icon);
      if (auto verified = verified_pixels(bitmap.Get())) {
        save_verified_icon(icon_backup_path(path), verified.Get());
        return verified;
      }
    }
    // Only resource-derived images enter this store. A Shell placeholder can never replace one.
    auto backup = icon_backup_path(path);
    if (GetFileAttributesW(backup.c_str()) != INVALID_FILE_ATTRIBUTES) {
      ComPtr<IWICBitmapDecoder> decoder;
      ComPtr<IWICBitmapFrameDecode> frame;
      if (SUCCEEDED(wic->CreateDecoderFromFilename(backup.c_str(), nullptr, GENERIC_READ,
                                                   WICDecodeMetadataCacheOnLoad, &decoder)) &&
          SUCCEEDED(decoder->GetFrame(0, &frame))) {
        if (auto verified = verified_pixels(frame.Get())) {
          retry = true;
          return verified;
        }
      }
    }
    if (desktop)
      return {};
    auto h = shell_image(path, 256);
    if (h) {
      ComPtr<IWICBitmap> bits;
      if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(h, nullptr, WICBitmapUsePremultipliedAlpha, &bits)))
        bits.As(&src);
      DeleteObject(h);
    }
  }
  return src;
}
static ComPtr<ID2D1Bitmap> upload(ID2D1RenderTarget *t, IWICBitmapSource *src) {
  ComPtr<IWICFormatConverter> cv;
  ComPtr<ID2D1Bitmap> out;
  if (src && SUCCEEDED(wic->CreateFormatConverter(&cv)) &&
      SUCCEEDED(cv->Initialize(src, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                               nullptr, 0, WICBitmapPaletteTypeCustom)))
    t->CreateBitmapFromWicBitmap(cv.Get(), &out);
  return out;
}
static ComPtr<ID2D1Bitmap> bitmap(ID2D1RenderTarget *t, const Str &path, bool file = false) {
  bool retry = false;
  return upload(t, image_source(path, file, retry).Get());
}
void refresh_due_icons(ULONGLONG now) {
  if (now >= nextIconRefresh) {
    nextIconRefresh = ULLONG_MAX;
    InvalidateRect(ui.hwnd, nullptr, FALSE);
  }
}
static void app_icon(Str target, Box b, const Str &name = {}, float rasterSize = 0) {
  if (target.empty())
    return;
  ImageKey key{std::move(target), physical_size(rasterSize ? rasterSize : b.w)};
  auto now = GetTickCount64();
  auto &image = images[key];
  if (now >= image.expires) {
    image.expires = now + 5000;
    if (const auto *icon = thumbnail(key, false)) {
      ComPtr<ID2D1Bitmap> bmp;
      auto props = BitmapProperties(PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
      if (SUCCEEDED(dc->CreateBitmap(SizeU(icon->width, icon->height), icon->data.data(),
                                     icon->width * 4, props, &bmp))) {
        image.bitmap = bmp;
        image.expires = icon->expires;
      }
    }
  }
  nextIconRefresh = std::min(nextIconRefresh, image.expires);
  if (image.bitmap) {
    b.x = std::round(b.x * ui.scale) / ui.scale;
    b.y = std::round(b.y * ui.scale) / ui.scale;
    dc->DrawBitmap(image.bitmap.Get(), rect(b));
  } else if (!name.empty()) {
    fill(dc.Get(), b, 7, ui.dark ? 0x444952 : 0xd9dce1);
    label(name.substr(0, 1), b, ui.dark ? 0xffffff : 0x283544, true, true);
  }
}
void refresh_group_icon(int group) {
  auto path = group_icon(group);
  for (auto i = images.lower_bound({path, 0}); i != images.end() && i->first.first == path;)
    i = images.erase(i);
  for (auto i = thumbnails.begin(); i != thumbnails.end();) {
    if (i->first.first == path) {
      thumbnailBytes -= i->second.data.size();
      i = thumbnails.erase(i);
    } else ++i;
  }
  InvalidateRect(ui.hwnd, nullptr, FALSE);
}
void layout() {
  const int rows = num(L"rows"), cap = rows * 3, n = num(L"count");
  ui.height = gridTop + rows * (tileHeight + tileGap) - tileGap + 11;
  ui.tabs.clear();
  ui.cells.clear();
  int shown = std::min(3, num(L"tabs"));
  ui.tabStart = std::clamp(ui.tabStart, 0, std::max(0, num(L"tabs") - shown));
  int sel = num(L"tab");
  if (sel < ui.tabStart)
    ui.tabStart = sel;
  if (sel >= ui.tabStart + shown)
    ui.tabStart = sel - shown + 1;
  ui.more = {ui.width - 43, 7, 32, 30};
  ui.pageLabel = {ui.more.x - 42, 7, 42, 30};
  float headerEnd = n > cap ? ui.pageLabel.x : ui.more.x;
  ui.back = {18, 7, headerEnd - 20, 30};
  float tabX = 13;
  float tabMax = (headerEnd - tabX) / std::max(1, shown) - 4;
  for (int j = 0; j < shown; j++) {
    int i = ui.tabStart + j;
    float width = std::clamp(30.f + get(L"tab-name", i).size() * 13.f, 57.f, 92.f);
    width = std::min(width, tabMax);
    ui.tabs.push_back({i, {tabX, 8, width, 28}});
    tabX += width + 4;
  }
  ui.page = std::clamp(ui.page, 0, std::max(0, (n - 1) / cap));
  float tileWidth = (ui.width - 26 - 2 * tileGap) / 3;
  for (int j = 0; j < cap && ui.page * cap + j < n; j++)
    ui.cells.push_back({ui.page * cap + j, {13 + (j % 3) * (tileWidth + tileGap),
                      gridTop + (j / 3) * (tileHeight + tileGap), tileWidth, tileHeight}});
}
void render() {
  if (!device()) {
    reset_renderer();
    return;
  }
  if (!frameTarget) {
    ComPtr<IDXGISurface> surface;
    auto prop = BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                  PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(swapchain->GetBuffer(0, IID_PPV_ARGS(&surface))) ||
        FAILED(dc->CreateBitmapFromDxgiSurface(surface.Get(), &prop, &frameTarget)))
      return;
    dc->SetTarget(frameTarget.Get());
  }
  dc->SetDpi(ui.scale * 96, ui.scale * 96);
  dc->BeginDraw();
  dc->Clear(ColorF(0, 0.f));
  auto fg = ui.dark ? 0xf2f4f8 : 0x1a2531, accent = ui.dark ? 0x9dcaff : 0x245e98;
  paint_glass();
  float t = std::clamp((GetTickCount64() - ui.shownAt) / 140.f, 0.f, 1.f);
  float remain = (1 - t) * (1 - t) * (1 - t);
  float zoom = 1 + (ui.motionScale - 1) * remain;
  dc->SetTransform(Matrix3x2F::Scale(zoom, zoom, Point2F(ui.width / 2, ui.height / 2)) *
                   Matrix3x2F::Translation(ui.motionX * remain, ui.motionY * remain));
  if (opacity) {
    auto frameTime = GetTickCount64();
    float alpha = ui.openingAt ? std::min(1.f, (frameTime - ui.openingAt) / 125.f) : 1.f;
    if (ui.closingAt)
      alpha *= std::max(0.f, 1.f - (frameTime - ui.closingAt) / 90.f);
    opacity->SetOpacity(alpha);
  }
  Str parent = get(L"parent");
  if (ui.taskbarDrop)
    label(L"松开加入 · " + get(L"group-name", num(L"group")), ui.back, accent, false, true);
  else if (parent.empty() && ui.tabs.size() == 1)
    label(get(L"tab-name", ui.tabs.front().index), ui.back, fg, false, true);
  else if (parent.empty()) {
    for (auto tab : ui.tabs) {
      bool sel = tab.index == num(L"tab");
      if (sel)
        fill(dc.Get(), tab.box, 12, 0xffffff, ui.dark ? .12f : .55f);
      label(get(L"tab-name", tab.index), tab.box, sel ? accent : fg, true, sel);
    }
  } else
    label(L"‹   " + parent, ui.back, accent, false, true);
  if (ui.cells.empty())
    label(L"将应用或文件夹拖到这里", {18, 98, ui.width - 36, 80}, fg);
  struct Offset {
    D2D1_POINT_2F pos{}, velocity{};
  };
  static std::map<int, Offset> offsets;
  static ULONGLONG lastPaint = 0;
  auto now = GetTickCount64();
  float elapsed = std::min(0.06f, (now - lastPaint) / 1000.f);
  lastPaint = now;
  auto cells = ui.cells;
  bool inSource = ui.dragging && num(L"tab") == ui.dragOriginTab;
  if (ui.dragging && !ui.outside)
    cells.push_back({-1, {0, 0, ui.cells.empty() ? 90.f : ui.cells.front().box.w, tileHeight}});
  if (!inSource)
    offsets.clear();
  for (auto c : cells) {
    auto r = c.box;
    bool floating = c.index < 0;
    if (inSource && c.index == ui.press)
      continue;
    bool group = floating ? !ui.dragChildren.empty() : get(L"kind", c.index) == L"subgroup";
    if (inSource && !floating) {
      int to = c.index;
      if (!ui.merge && ui.over >= 0) {
        if (ui.press < c.index && c.index <= ui.over)
          --to;
        else if (ui.over <= c.index && c.index < ui.press)
          ++to;
      }
      auto slot = std::find_if(ui.cells.begin(), ui.cells.end(), [to](Cell x) { return x.index == to; });
      float dx = 0, dy = 0;
      if (slot != ui.cells.end()) {
        dx = slot->box.x - r.x;
        dy = slot->box.y - r.y;
      }
      auto &spring = offsets[c.index];
      // Integrate a damped spring in short steps even if the display misses a frame.
      for (float remaining = elapsed; remaining > 0; remaining -= .008f) {
        float dt = std::min(remaining, .008f);
        spring.velocity.x += ((dx - spring.pos.x) * 520 - 37 * spring.velocity.x) * dt;
        spring.velocity.y += ((dy - spring.pos.y) * 520 - 37 * spring.velocity.y) * dt;
        spring.pos.x += spring.velocity.x * dt;
        spring.pos.y += spring.velocity.y * dt;
      }
      r.x += spring.pos.x;
      r.y += spring.pos.y;
    } else if (floating) {
      POINT cursor = ui.last;
      ScreenToClient(ui.hwnd, &cursor);
      r.x = cursor.x / ui.scale - r.w / 2;
      r.y = cursor.y / ui.scale - r.h / 2;
      fill(dc.Get(), r, 12, ui.dark ? 0x333c48 : 0xe9eff9, .95f);
    }
    if (ui.merge && c.index == ui.over)
      fill(dc.Get(), {r.x + 15, r.y + 2, r.w - 30, 54}, 13, accent, .35f);
    float lift = floating || ui.dragging || ui.taskbarDrop ? 0.f : hover_lift(c.index, now);
    if (!floating && c.index == ui.over)
      fill(dc.Get(), r, 11, accent, .25f);
    else if (lift > 0)
      paint_lift_shadow(r.x + r.w / 2, r.y + r.h / 2 + appSize / 2 + 2, lift);
    float motion = ui.animations ? lift : 0.f;
    float centerX = r.x + r.w / 2, centerY = r.y + r.h / 2 - 4.f * motion;
    D2D1_MATRIX_3X2_F previous;
    dc->GetTransform(&previous);
    float scale = 1 + (hoverScale - 1) * motion;
    dc->SetTransform(Matrix3x2F::Scale(scale, scale, Point2F(centerX, centerY)) * previous);
    float x = centerX - appSize / 2, y = centerY - appSize / 2;
    const auto name = floating ? ui.dragName : get(L"name", c.index);
    if (group) {
      fill(dc.Get(), {x, y, appSize, appSize}, 9, accent, .17f);
      for (int k = 0; k < 4; k++)
        app_icon(floating ? ui.dragChildren[k] : get(L"target", c.index, k),
                 {x + 3 + (k % 2) * 16.f, y + 3 + (k / 2) * 16.f, 14, 14});
    } else
      app_icon(floating ? ui.dragTarget : get(L"target", c.index), {x, y, appSize, appSize},
               name, appRasterSize);
    dc->SetTransform(previous);
    if (!floating && c.index < (int)ui.windows.size() && !ui.windows[c.index].empty()) {
      auto &v = ui.windows[c.index];
      bool active = v.size() > 1 || v[0].hwnd == ui.previous;
      float w = active ? 10.f : 4.f;
      fill(dc.Get(), {centerX - w / 2, r.y + r.h - 6, w, 2.5f}, 1.25f, active ? accent : fg, .70f);
    }
  }
  for (int i = 0; i < 3; i++)
    fill(dc.Get(), {ui.more.x + 10 + i * 5.f, ui.more.y + 14, 2.5f, 2.5f}, 1.25f, fg, .65f);
  int pages = (num(L"count") + num(L"rows") * 3 - 1) / (num(L"rows") * 3);
  if (pages > 1 && !ui.taskbarDrop)
    label(std::to_wstring(ui.page + 1) + L" / " + std::to_wstring(pages),
          ui.pageLabel, fg);
  dc->SetTransform(Matrix3x2F::Identity());
  auto hr = dc->EndDraw();
  if (FAILED(hr) || FAILED(swapchain->Present(IsWindowVisible(ui.hwnd) ? 1 : 0, 0)))
    reset_renderer();
  else
    comp->Commit();
}
extern "C" bool bs_svg(const wchar_t *, BYTE *);
static ComPtr<ID2D1Bitmap> icon_bitmap(ID2D1RenderTarget *t, const Str &file) {
  if (_wcsicmp(PathFindExtensionW(file.c_str()), L".svg"))
    return bitmap(t, file, true);
  std::vector<BYTE> pixels(256 * 256 * 4);
  if (!bs_svg(file.c_str(), pixels.data()))
    return {};
  ComPtr<ID2D1Bitmap> bmp;
  auto prop = BitmapProperties(PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  t->CreateBitmap(SizeU(256, 256), pixels.data(), 1024, prop, &bmp);
  return bmp;
}

bool valid_icon_file(const Str &path) {
  if (!imaging())
    return false;
  if (_wcsicmp(PathFindExtensionW(path.c_str()), L".svg") == 0) {
    std::vector<BYTE> pixels(256 * 256 * 4);
    return bs_svg(path.c_str(), pixels.data());
  }
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  return SUCCEEDED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnLoad, &decoder)) &&
         SUCCEEDED(decoder->GetFrame(0, &frame));
}
bool write_icon(const Str &path) {
  if (!imaging())
    return false;
  ComPtr<IWICBitmap> canvas;
  ComPtr<ID2D1RenderTarget> rt;
  if (FAILED(
          wic->CreateBitmap(256, 256, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &canvas)) ||
      FAILED(factory->CreateWicBitmapRenderTarget(canvas.Get(), RenderTargetProperties(), &rt)))
    return false;
  rt->BeginDraw();
  rt->Clear(ColorF(0, 0.f));
  auto mode = get(L"mode"), file = get(L"glyph"), tint = get(L"tint");
  unsigned color = tint.size() == 7 ? wcstoul(tint.c_str() + 1, nullptr, 16) : 0x4579ba;
  ComPtr<ID2D1Bitmap> symbol;
  if (mode != L"auto_2x2" && !file.empty())
    symbol = icon_bitmap(rt.Get(), file);
  if (!symbol)
    mode = L"auto_2x2";
  if (mode != L"custom_raw") {
    D2D1_GRADIENT_STOP stops[] = {{0, ColorF(color, .76f)}, {1, ColorF(color, .99f)}};
    ComPtr<ID2D1GradientStopCollection> sc;
    ComPtr<ID2D1LinearGradientBrush> gradient;
    fill(rt.Get(), {16, 16, 224, 224}, 50, 0xcadced, .96f);
    if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &sc)) &&
        SUCCEEDED(rt->CreateLinearGradientBrush(
            LinearGradientBrushProperties(Point2F(46, 24), Point2F(202, 232)), sc.Get(), &gradient)))
      rt->FillRoundedRectangle(RoundedRect(RectF(24, 24, 232, 232), 44, 44), gradient.Get());
  }
  if (mode == L"auto_2x2") {
    for (int j = 0; j < 4; j++) {
      auto bmp = bitmap(rt.Get(), get(L"preview", j));
      Box tile{38 + (j % 2) * 98.f, 38 + (j / 2) * 98.f, 82, 82};
      if (bmp)
        rt->DrawBitmap(bmp.Get(), rect(tile));
      else
        for (int k = 0; k < 4; k++) {
          auto child = bitmap(rt.Get(), get(L"preview", j, k));
          if (child)
            rt->DrawBitmap(child.Get(),
                           rect({tile.x + (k % 2) * 42.f, tile.y + (k / 2) * 42.f, 40, 40}));
        }
    }
  } else {
    Box area = mode == L"custom_raw" ? Box{0, 0, 256, 256} : Box{68, 68, 120, 120};
    auto size = symbol->GetSize();
    float scale = std::min(area.w / size.width, area.h / size.height);
    float w = size.width * scale, h = size.height * scale;
    rt->DrawBitmap(symbol.Get(), rect({area.x + (area.w - w) / 2, area.y + (area.h - h) / 2, w, h}));
  }
  if (FAILED(rt->EndDraw()))
    return false;
  rt.Reset();
  std::vector<std::vector<BYTE>> frames;
  int sizes[] = {256, 64, 48, 32, 24, 16};
  for (int size : sizes) {
    ComPtr<IWICBitmapScaler> scale;
    if (FAILED(wic->CreateBitmapScaler(&scale)) ||
        FAILED(scale->Initialize(canvas.Get(), size, size, WICBitmapInterpolationModeHighQualityCubic)))
      return false;
    frames.push_back(png_bytes(scale.Get()));
    if (frames.back().empty())
      return false;
  }
  Str tmp = path + L".tmp";
  std::ofstream out(std::filesystem::path(tmp), std::ios::binary);
  auto write = [&](unsigned v, int bytes) { out.write(reinterpret_cast<char *>(&v), bytes); };
  write(0, 2);
  write(1, 2);
  write(6, 2);
  unsigned offset = 102;
  for (int i = 0; i < 6; i++) {
    write(sizes[i], 1);
    write(sizes[i], 1);
    write(0, 2);
    write(1, 2);
    write(32, 2);
    write((unsigned)frames[i].size(), 4);
    write(offset, 4);
    offset += (unsigned)frames[i].size();
  }
  for (auto &f : frames)
    out.write((char *)f.data(), f.size());
  out.close();
  return out.good() &&
         MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}
