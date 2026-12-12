#pragma once

#include <flutter/texture_registrar.h>

#include "rendering/texture_bridge.h"

namespace webview_plus {

class TextureBridgeGpu : public TextureBridge {
 public:
  TextureBridgeGpu(GraphicsContext* graphics_context,
                   ABI::Windows::UI::Composition::IVisual* visual);

  const FlutterDesktopGpuSurfaceDescriptor* GetSurfaceDescriptor(size_t width,
                                                                 size_t height);

 protected:
  void StopInternal() override;

 private:
  FlutterDesktopGpuSurfaceDescriptor surface_descriptor_ = {};
  Size surface_size_ = {0, 0};
  Microsoft::WRL::ComPtr<ID3D11Texture2D> surface_;
  Microsoft::WRL::ComPtr<IDXGIResource> dxgi_surface_;
  // Vue « render target » de `surface_` : sert à effacer la zone hors
  // contenu quand le pool de capture est plus grand que la page.
  Microsoft::WRL::ComPtr<ID3D11RenderTargetView> surface_rtv_;
  // Taille de la page lors de la dernière copie (évite d'effacer à chaque
  // frame les bandes hors page).
  UINT copied_content_w_ = 0;
  UINT copied_content_h_ = 0;

  void ProcessFrame(Microsoft::WRL::ComPtr<ID3D11Texture2D> src_texture,
                    ABI::Windows::Graphics::SizeInt32 content);
  void EnsureSurface(uint32_t width, uint32_t height);
};

}  // namespace webview_plus
