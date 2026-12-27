#pragma once

#include "MyRenderHandler.h"
#include "PageFrame.h"
#include "PortraitPicture.h"
#include "TextToDraw.h"
#include <DirectXTK/CommonStates.h>
#include <DirectXTK/SpriteBatch.h>
#include <DirectXTK/SpriteFont.h>
#include <Signal.hpp>
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <vector>
#include <wrl.h>

struct IDXGISwapChain;
struct ID3D11Texture2D;
struct ID3D11ShaderResourceView;
struct ID3D11DeviceContext;
struct ID3D11Device;

namespace CEFUtils {
struct DX11RenderHandler : MyRenderHandler
{
  static bool& Visible()
  {
    static bool g_visible = false;
    return g_visible;
  }

  // Thornswood #3130: true while the page's loading screen is up, from the
  // game's Loading Menu opening until the world is on the screen
  // (LoadingScreen::Cover). Written on the game's thread, read on the thread
  // that presents.
  static std::atomic<bool>& Loading()
  {
    static std::atomic<bool> g_loading{ false };
    return g_loading;
  }

  // Thornswood #10187: true from the game's Fader Menu opening to its closing,
  // while the screen is black before and after a load. Written and read on
  // the same threads as Loading().
  static std::atomic<bool>& Fading()
  {
    static std::atomic<bool> g_fading{ false };
    return g_fading;
  }

  // Thornswood #7481: whether the frame last presented drew the page's
  // cursor. Written by Render, read by MyInputListener before it hands the
  // page a press (PagePresses.h says why).
  static std::atomic<bool>& CursorDrawn()
  {
    static std::atomic<bool> g_cursorDrawn{ false };
    return g_cursorDrawn;
  }

  // Thornswood: where the game keeps its menu cursor, given once by
  // MyInputListener, so a frame draws the page's arrow where the cursor is
  // when that frame is drawn. The game writes it, on its own thread.
  struct CursorPlace
  {
    const float* x;
    const float* y;
  };
  static std::atomic<const CursorPlace*>& GameCursor()
  {
    static std::atomic<const CursorPlace*> g_gameCursor{ nullptr };
    return g_gameCursor;
  }

  // Thornswood #9329: the picture of the character the page asks to keep.
  static PortraitPicture& Portrait()
  {
    static PortraitPicture g_portrait;
    return g_portrait;
  }

  struct Renderer
  {
    Renderer() = default;
    virtual ~Renderer() = default;
    [[nodiscard]] virtual IDXGISwapChain* GetSwapChain() const noexcept = 0;

    TP_NOCOPYMOVE(Renderer);
  };

  explicit DX11RenderHandler(Renderer* apRenderer) noexcept;
  virtual ~DX11RenderHandler();

  TP_NOCOPYMOVE(DX11RenderHandler);

  void Create() override;
  void Render(const ObtainTextsToDrawFunction& obtainTextsToDraw) override;
  void Reset() override;

  void GetViewRect(CefRefPtr<CefBrowser> browser, CefRect& rect) override;
  void OnPaint(CefRefPtr<CefBrowser> browser, PaintElementType type,
               const RectList& dirtyRects, const void* buffer, int width,
               int height) override;
  void OnPopupShow(CefRefPtr<CefBrowser> browser, bool show) override;
  void OnPopupSize(CefRefPtr<CefBrowser> browser,
                   const CefRect& rect) override;

  IMPLEMENT_REFCOUNTING(DX11RenderHandler);

protected:
  void GetRenderTargetSize();
  void CreateRenderTexture();
  void Upload();
  void KeepPortrait();

private:
  uint32_t m_width{ 0 };
  uint32_t m_height{ 0 };

  Microsoft::WRL::ComPtr<ID3D11Texture2D> m_pTexture;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_pCursorTexture;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_pTextureView;
  std::mutex m_textureLock;
  std::mutex m_createLock;
  bool isCreateLock = false;
  Renderer* m_pRenderer;

  // Thornswood #7582: the page's newest picture (with an open popup over
  // it, #6882), kept from CEF's paint until the next frame takes it.
  PageFrame m_frame;

  Microsoft::WRL::ComPtr<ID3D11Device> m_pDevice;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_pImmediateContext;

  std::unique_ptr<::DirectX::SpriteBatch> m_pSpriteBatch;

  std::unique_ptr<::DirectX::CommonStates> m_pStates;

  std::map<std::string, std::unique_ptr<::DirectX::SpriteFont>> m_pFonts;
};
}
