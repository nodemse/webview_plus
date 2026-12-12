#include "rendering/texture_bridge.h"

#include <windows.foundation.h>

#include <algorithm>

#include "util/direct3d11.interop.h"
#include "util/logging.h"

namespace webview_plus {
namespace {
// 2 tampons : avec un seul, une nouvelle frame ne peut pas être capturée tant
// que la précédente n'est pas rendue -> saccades pendant un redimensionnement.
const int kNumBuffers = 2;

// Le pool de capture est arrondi au multiple supérieur de `kPoolGranularity`
// pixels : pendant un redimensionnement, il n'est recréé qu'en franchissant
// un palier (au lieu de chaque pixel). Il n'est réduit que s'il dépasse le
// besoin de plus de `kPoolShrinkSlack` (évite les allers-retours).
const INT32 kPoolGranularity = 128;
const INT32 kPoolShrinkSlack = 2 * kPoolGranularity;

INT32 RoundUpToGranularity(INT32 v) {
  if (v < 1) v = 1;
  return ((v + kPoolGranularity - 1) / kPoolGranularity) * kPoolGranularity;
}
}  // namespace

ABI::Windows::Graphics::SizeInt32 TextureBridge::PoolSizeFor(
    ABI::Windows::Graphics::SizeInt32 needed) {
  return {RoundUpToGranularity(needed.Width),
          RoundUpToGranularity(needed.Height)};
}

bool TextureBridge::PoolNeedsRecreate(
    ABI::Windows::Graphics::SizeInt32 needed) const {
  if (needed.Width <= 0 || needed.Height <= 0) return false;
  if (needed.Width > pool_size_.Width || needed.Height > pool_size_.Height) {
    return true;  // contenu rogné : agrandir tout de suite
  }
  const auto ideal = PoolSizeFor(needed);
  return pool_size_.Width - ideal.Width > kPoolShrinkSlack ||
         pool_size_.Height - ideal.Height > kPoolShrinkSlack;
}

void TextureBridge::RecreatePool(ABI::Windows::Graphics::SizeInt32 needed) {
  const auto size = PoolSizeFor(needed);
  if (size.Width == pool_size_.Width && size.Height == pool_size_.Height) {
    return;
  }
  pool_size_ = size;
  frame_pool_->Recreate(
      graphics_context_->device(),
      static_cast<ABI::Windows::Graphics::DirectX::DirectXPixelFormat>(
          kPixelFormat),
      kNumBuffers, size);
}

TextureBridge::TextureBridge(GraphicsContext* graphics_context,
                             ABI::Windows::UI::Composition::IVisual* visual)
    : graphics_context_(graphics_context) {
  capture_item_ =
      graphics_context_->CreateGraphicsCaptureItemFromVisual(visual);
  if (!capture_item_) {
    return;
  }

  capture_item_->add_Closed(
      Microsoft::WRL::Callback<ABI::Windows::Foundation::ITypedEventHandler<
          ABI::Windows::Graphics::Capture::GraphicsCaptureItem*, IInspectable*>>(
          [](ABI::Windows::Graphics::Capture::IGraphicsCaptureItem* item,
             IInspectable* args) -> HRESULT {
            util::LogWarning("Capture item was closed.");
            return S_OK;
          })
          .Get(),
      &on_closed_token_);
}

TextureBridge::~TextureBridge() {
  const std::lock_guard<std::mutex> lock(mutex_);
  StopInternal();
  if (capture_item_) {
    capture_item_->remove_Closed(on_closed_token_);
  }
}

bool TextureBridge::Start() {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (is_running_ || !capture_item_) {
    return false;
  }

  ABI::Windows::Graphics::SizeInt32 size;
  capture_item_->get_Size(&size);
  size = PoolSizeFor(size);

  frame_pool_ = graphics_context_->CreateCaptureFramePool(
      graphics_context_->device(),
      static_cast<ABI::Windows::Graphics::DirectX::DirectXPixelFormat>(
          kPixelFormat),
      kNumBuffers, size);
  if (!frame_pool_) {
    return false;
  }
  pool_size_ = size;

  frame_pool_->add_FrameArrived(
      Microsoft::WRL::Callback<ABI::Windows::Foundation::ITypedEventHandler<
          ABI::Windows::Graphics::Capture::Direct3D11CaptureFramePool*,
          IInspectable*>>(
          [this](ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePool*
                     pool,
                 IInspectable* args) -> HRESULT {
            OnFrameArrived();
            return S_OK;
          })
          .Get(),
      &on_frame_arrived_token_);

  if (FAILED(frame_pool_->CreateCaptureSession(capture_item_.Get(),
                                               capture_session_.GetAddressOf()))) {
    util::LogWarning("Creating capture session failed.");
    return false;
  }

  if (SUCCEEDED(capture_session_->StartCapture())) {
    is_running_ = true;
    return true;
  }

  return false;
}

void TextureBridge::Stop() {
  const std::lock_guard<std::mutex> lock(mutex_);
  StopInternal();
}

void TextureBridge::StopInternal() {
  if (is_running_) {
    is_running_ = false;
    frame_pool_->remove_FrameArrived(on_frame_arrived_token_);
    auto closable =
        capture_session_.Get();
    if (closable) {
      Microsoft::WRL::ComPtr<ABI::Windows::Foundation::IClosable> closable_iface;
      if (SUCCEEDED(capture_session_.As(&closable_iface)) && closable_iface) {
        closable_iface->Close();
      }
    }
    capture_session_ = nullptr;
  }
}

void TextureBridge::OnFrameArrived() {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (!is_running_) {
    return;
  }

  bool has_frame = false;

  Microsoft::WRL::ComPtr<ABI::Windows::Graphics::Capture::IDirect3D11CaptureFrame>
      frame;
  auto hr = frame_pool_->TryGetNextFrame(frame.GetAddressOf());
  if (SUCCEEDED(hr) && frame) {
    // Taille réelle du contenu capturé (le pool peut être plus grand : la page
    // occupe alors le coin haut-gauche de la surface).
    ABI::Windows::Graphics::SizeInt32 content = {0, 0};
    if (FAILED(frame->get_ContentSize(&content))) {
      content = {0, 0};
    }

    Microsoft::WRL::ComPtr<
        ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DSurface>
        frame_surface;

    if (SUCCEEDED(frame->get_Surface(frame_surface.GetAddressOf()))) {
      Microsoft::WRL::ComPtr<IInspectable> inspectable;
      if (SUCCEEDED(frame_surface.As(&inspectable))) {
        auto texture =
            util::TryGetDXGIInterfaceFromObject<ID3D11Texture2D>(inspectable);
        if (texture) {
          last_frame_ = texture;
          last_content_ = content;
          frame_dirty_ = true;
        }
        has_frame = texture && !ShouldDropFrame();
      }
    }

    // Contenu plus grand que le pool (rogné) ou pool beaucoup trop grand :
    // UN SEUL Recreate, au palier supérieur (voir `PoolSizeFor`).
    if (PoolNeedsRecreate(content)) {
      RecreatePool(content);
      needs_update_ = false;
    }
  }

  if (needs_update_) {
    needs_update_ = false;
    ABI::Windows::Graphics::SizeInt32 size;
    if (SUCCEEDED(capture_item_->get_Size(&size)) && PoolNeedsRecreate(size)) {
      RecreatePool(size);
    }
  }

  if (has_frame && frame_available_) {
    frame_available_();
  }
}

bool TextureBridge::ShouldDropFrame() {
  if (!frame_duration_.has_value()) {
    return false;
  }
  auto now = std::chrono::high_resolution_clock::now();

  bool should_drop_frame = false;
  if (last_frame_timestamp_.has_value()) {
    auto diff = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - last_frame_timestamp_.value());
    should_drop_frame = diff < frame_duration_.value();
  }

  if (!should_drop_frame) {
    last_frame_timestamp_ = now;
  }
  return should_drop_frame;
}

void TextureBridge::EnsurePoolCovers(int width, int height) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (!frame_pool_ || !is_running_) return;
  const ABI::Windows::Graphics::SizeInt32 needed = {width, height};
  if (PoolNeedsRecreate(needed)) {
    RecreatePool(needed);
  }
}

void TextureBridge::NotifySurfaceSizeChanged() {
  const std::lock_guard<std::mutex> lock(mutex_);
  needs_update_ = true;
}

void TextureBridge::SetFpsLimit(std::optional<int> max_fps) {
  const std::lock_guard<std::mutex> lock(mutex_);
  auto value = max_fps.value_or(0);
  if (value != 0) {
    frame_duration_ = FrameDuration(1000.0 / value);
  } else {
    frame_duration_.reset();
    last_frame_timestamp_.reset();
  }
}

}  // namespace webview_plus
