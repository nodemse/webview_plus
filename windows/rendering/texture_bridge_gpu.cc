#include "rendering/texture_bridge_gpu.h"

#include <d3d11_1.h>

#include <algorithm>

#include "util/logging.h"

namespace webview_plus {

TextureBridgeGpu::TextureBridgeGpu(
    GraphicsContext* graphics_context,
    ABI::Windows::UI::Composition::IVisual* visual)
    : TextureBridge(graphics_context, visual) {
  surface_descriptor_.struct_size = sizeof(FlutterDesktopGpuSurfaceDescriptor);
  surface_descriptor_.format = kFlutterDesktopPixelFormatNone;
}

void TextureBridgeGpu::ProcessFrame(
    Microsoft::WRL::ComPtr<ID3D11Texture2D> src_texture,
    ABI::Windows::Graphics::SizeInt32 content) {
  D3D11_TEXTURE2D_DESC desc;
  src_texture->GetDesc(&desc);

  const auto width = desc.Width;
  const auto height = desc.Height;

  // La surface partagée suit la taille du POOL (arrondie, voir
  // `TextureBridge::PoolSizeFor`), pas celle de la page : elle n'est donc
  // recréée (nouveau handle DXGI à réimporter par Flutter) qu'aux paliers.
  EnsureSurface(width, height);
  if (!surface_) return;

  auto device_context = graphics_context_->d3d_device_context();
  const UINT content_w =
      content.Width > 0 ? std::min<UINT>(content.Width, width) : width;
  const UINT content_h =
      content.Height > 0 ? std::min<UINT>(content.Height, height) : height;
  if (content_w == width && content_h == height) {
    device_context->CopyResource(surface_.Get(), src_texture.Get());
  } else {
    // Hors de la page, la surface peut contenir des restes d'une frame plus
    // grande. On n'efface QUE les bandes hors page (droite, bas), et
    // seulement quand la taille du contenu a changé : la page elle-même n'est
    // jamais effacée, donc Flutter (qui lit la même texture partagée) ne
    // peut pas tomber sur une image vide.
    if (surface_rtv_ && (content_w != copied_content_w_ ||
                         content_h != copied_content_h_)) {
      const FLOAT transparent[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1;
      if (SUCCEEDED(device_context->QueryInterface(
              IID_PPV_ARGS(context1.GetAddressOf()))) && context1) {
        D3D11_RECT rects[2];
        UINT count = 0;
        if (content_w < width) {
          rects[count++] = {static_cast<LONG>(content_w), 0,
                            static_cast<LONG>(width),
                            static_cast<LONG>(height)};
        }
        if (content_h < height) {
          rects[count++] = {0, static_cast<LONG>(content_h),
                            static_cast<LONG>(content_w),
                            static_cast<LONG>(height)};
        }
        if (count > 0) {
          context1->ClearView(surface_rtv_.Get(), transparent, rects, count);
        }
      } else {
        device_context->ClearRenderTargetView(surface_rtv_.Get(), transparent);
      }
    }
    D3D11_BOX box = {0, 0, 0, content_w, content_h, 1};
    device_context->CopySubresourceRegion(surface_.Get(), 0, 0, 0, 0,
                                          src_texture.Get(), 0, &box);
  }
  copied_content_w_ = content_w;
  copied_content_h_ = content_h;
  device_context->Flush();
}

void TextureBridgeGpu::EnsureSurface(uint32_t width, uint32_t height) {
  if (!surface_ || surface_size_.width != width ||
      surface_size_.height != height) {
    D3D11_TEXTURE2D_DESC dst_desc = {};
    dst_desc.ArraySize = 1;
    dst_desc.MipLevels = 1;
    dst_desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    dst_desc.CPUAccessFlags = 0;
    dst_desc.Format = static_cast<DXGI_FORMAT>(kPixelFormat);
    dst_desc.Width = width;
    dst_desc.Height = height;
    dst_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    dst_desc.SampleDesc.Count = 1;
    dst_desc.SampleDesc.Quality = 0;
    dst_desc.Usage = D3D11_USAGE_DEFAULT;

    surface_ = nullptr;
    surface_rtv_ = nullptr;
    copied_content_w_ = 0;  // nouvelle surface : effacer les bandes hors page
    copied_content_h_ = 0;
    if (!SUCCEEDED(graphics_context_->d3d_device()->CreateTexture2D(
            &dst_desc, nullptr, surface_.GetAddressOf()))) {
      util::LogWarning("Creating intermediate texture failed.");
      return;
    }
    if (FAILED(graphics_context_->d3d_device()->CreateRenderTargetView(
            surface_.Get(), nullptr, surface_rtv_.GetAddressOf()))) {
      surface_rtv_ = nullptr;  // non bloquant : seule la zone hors page reste
    }

    HANDLE shared_handle;
    if (FAILED(surface_.As(&dxgi_surface_)) || !dxgi_surface_) {
      util::LogWarning("Creating DXGI surface failed.");
      return;
    }
    dxgi_surface_->GetSharedHandle(&shared_handle);

    surface_descriptor_.handle = shared_handle;
    surface_descriptor_.width = surface_descriptor_.visible_width = width;
    surface_descriptor_.height = surface_descriptor_.visible_height = height;
    surface_descriptor_.release_context = surface_.Get();
    surface_descriptor_.release_callback = [](void* release_context) {
      auto texture = reinterpret_cast<ID3D11Texture2D*>(release_context);
      texture->Release();
    };

    surface_size_ = {width, height};
    // Prévient l'hôte de la taille réellement livrée à Flutter (voir
    // `onTextureSize` côté Dart : la texture est affichée à sa taille native
    // au lieu d'être étirée pendant un redimensionnement).
    if (surface_size_changed_) {
      surface_size_changed_(surface_size_);
    }
  }
}

const FlutterDesktopGpuSurfaceDescriptor*
TextureBridgeGpu::GetSurfaceDescriptor(size_t width, size_t height) {
  const std::lock_guard<std::mutex> lock(mutex_);

  if (!is_running_) {
    return nullptr;
  }

  // Copie GPU seulement si une NOUVELLE frame est arrivée : pendant un
  // redimensionnement, Flutter redemande la texture à chaque frame qu'il
  // compose, même quand WebView2 n'a rien produit de neuf.
  if (last_frame_ && (frame_dirty_ || !surface_)) {
    ProcessFrame(last_frame_, last_content_);
    frame_dirty_ = false;
  }

  if (surface_) {
    surface_->AddRef();
  }

  return &surface_descriptor_;
}

void TextureBridgeGpu::StopInternal() {
  TextureBridge::StopInternal();
  surface_rtv_ = nullptr;
  surface_ = nullptr;
}

}  // namespace webview_plus
