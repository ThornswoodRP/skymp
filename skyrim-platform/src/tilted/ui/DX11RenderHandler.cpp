#include "DInputHook.hpp"
#include "PageCursor.h"
#include "PagePointer.hpp"
#include "TextToDraw.h"
#include <DX11RenderHandler.h>
#include <DirectXColors.h>
#include <DirectXTK/DDSTextureLoader.h>
#include <DirectXTK/ScreenGrab.h>
#include <DirectXTK/SimpleMath.h>
#include <DirectXTK/WICTextureLoader.h>
#include <LoadingScreen.h>
#include <OverlayClient.h>
#include <algorithm>
#include <cmrc/cmrc.hpp>
#include <codecvt>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <iterator>
#include <spdlog/spdlog.h>
#include <string>
#include <wincodec.h>

CMRC_DECLARE(skyrim_plugin_resources);

namespace CEFUtils {
DX11RenderHandler::DX11RenderHandler(Renderer* apRenderer) noexcept
  : m_pRenderer(apRenderer)
{
  // So we need to lock this until we have the window dimension as a background
  // CEF thread will attempt to get it before we have it
  m_createLock.lock();
  isCreateLock = true;
}

DX11RenderHandler::~DX11RenderHandler() = default;

void DX11RenderHandler::Render(
  const ObtainTextsToDrawFunction& obtainTextsToDraw)
{
  // We need the context first
  if (!m_pImmediateContext) {
    Create();

    if (!m_pImmediateContext) {
      PagePointer::Start().Presented({});
      CursorDrawn() = false;
      return;
    }
  }

  GetRenderTargetSize();
  KeepPortrait();

  // Thornswood #7582: the page's newest picture into its texture, here on
  // the thread that draws the frame, once per frame (PageFrame.h says why).
  {
    std::unique_lock<std::mutex> _(m_textureLock);
    Upload();
  }

  // Thornswood #3130: while the Loading Menu is open nothing of Skyrim's own
  // loading screen reaches the screen; the frame is the page's dark under
  // the page (LoadingScreen.h). The target cleared is the one the page is
  // drawn to and sized from (GetRenderTargetSize), the frame being presented.
  if (LoadingScreen::ShouldCover(Loading())) {
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> pRenderTargetView;
    m_pImmediateContext->OMGetRenderTargets(
      1, pRenderTargetView.ReleaseAndGetAddressOf(), nullptr);
    if (pRenderTargetView) {
      m_pImmediateContext->ClearRenderTargetView(pRenderTargetView.Get(),
                                                 LoadingScreen::kCover);
    }
  }

  m_pSpriteBatch->Begin(DirectX::SpriteSortMode_Deferred,
                        m_pStates->NonPremultiplied());

  if (LoadingScreen::ShouldDraw(Visible(), Loading())) {
    std::unique_lock<std::mutex> _(m_textureLock);

    if (m_pTextureView) {
      m_pSpriteBatch->Draw(m_pTextureView.Get(),
                           DirectX::SimpleMath::Vector2(0.f, 0.f), nullptr,
                           DirectX::Colors::White, 0.f);
    }
  }

  // obtainTextsToDraw is expected to do nothing if IsVisible is set to false
  // NB: this code is active even if browser backend is nirnlab (for now)
  // Not while the game loads or the screen is black (LoadingScreen.h).
  if (LoadingScreen::ShouldDrawTexts(Loading(), Fading())) {
    obtainTextsToDraw([&](const TextToDraw& textToDraw) {
      static_assert(
        std::is_same_v<std::decay_t<decltype(textToDraw.string.c_str()[0])>,
                       wchar_t>);

      std::wstring_convert<std::codecvt_utf8_utf16<wchar_t>> conv;

      auto& font = m_pFonts[conv.to_bytes(textToDraw.fontName)];

      if (!font)
        return;

      auto origin = DirectX::SimpleMath::Vector2(
                      font->MeasureString(textToDraw.string.c_str())) /
        2;

      DirectX::XMVECTORF32 color = { static_cast<float>(textToDraw.color[0]),
                                     static_cast<float>(textToDraw.color[1]),
                                     static_cast<float>(textToDraw.color[2]),
                                     static_cast<float>(textToDraw.color[3]) };

      font->DrawString(m_pSpriteBatch.get(), textToDraw.string.c_str(),
                       DirectX::XMFLOAT2(textToDraw.x, textToDraw.y), color,
                       textToDraw.rotation, origin, textToDraw.size,
                       textToDraw.effects, textToDraw.layerDepth);
    });
  }

  bool& focusFlag = CEFUtils::DInputHook::ChromeFocus();
  bool cursorDrawn = false;
  StartCursor::Place startupTip;

  if (Visible() && focusFlag) {
    // Thornswood #10410: the Windows pointer until the game has a cursor of
    // its own, then the game's (StartCursor.h).
    float x = m_cursorX;
    float y = m_cursorY;
    if (PagePointer::Start().Ours()) {
      const auto place = PagePointer::Now();
      startupTip = place;
      x = place.shown ? place.x : -1.f;
      y = place.shown ? place.y : -1.f;
    } else if (const auto game = GameCursor().load();
               game && x >= 0 && y >= 0) {
      // Where the game has it in this very frame. m_cursorX and Y were read
      // before the frame's motion was added, so the arrow drawn there was
      // always a frame behind the hand; they still say whether it is shown.
      x = *game->x;
      y = *game->y;
    }
    if (m_pCursorTexture && x >= 0 && y >= 0) {
      m_pSpriteBatch->Draw(
        m_pCursorTexture.Get(), DirectX::SimpleMath::Vector2(x, y), nullptr,
        DirectX::Colors::White, 0.f,
        DirectX::SimpleMath::Vector2(PageCursor::kTipX, PageCursor::kTipY),
        PageCursor::Scale(static_cast<float>(m_width),
                          static_cast<float>(m_height)));
      cursorDrawn = true;
      static bool firstCursorTold = false;
      if (!firstCursorTold) {
        firstCursorTold = true;
        spdlog::info("cursor, first drawn: at {:.0f},{:.0f} of the page "
                     "({}x{}), {}",
                     x, y, m_width, m_height,
                     PagePointer::Start().Ours() ? "the Windows pointer"
                                                 : "the game's menu cursor");
      }
    }
  }

  m_pSpriteBatch->End();

  if (PagePointer::Start().Ours())
    PagePointer::Start().Presented(
      cursorDrawn ? startupTip : StartCursor::Place{});

  // Thornswood #7481. Said once a frame, when it is known: the thread that
  // reads the mouse is not always this one, and a press it took while a frame
  // was being drawn must not find the cursor gone (#10410).
  CursorDrawn() = cursorDrawn;
}

void DX11RenderHandler::Reset()
{
  Create();
}

void DX11RenderHandler::Create()
{
  const auto hr = m_pRenderer->GetSwapChain()->GetDevice(
    IID_ID3D11Device,
    reinterpret_cast<void**>(m_pDevice.ReleaseAndGetAddressOf()));

  if (FAILED(hr))
    return;

  m_pDevice->GetImmediateContext(m_pImmediateContext.ReleaseAndGetAddressOf());

  if (!m_pImmediateContext)
    return;

  GetRenderTargetSize();

  m_pSpriteBatch =
    std::make_unique<DirectX::SpriteBatch>(m_pImmediateContext.Get());

  m_pStates = std::make_unique<DirectX::CommonStates>(m_pDevice.Get());

  if (FAILED(DirectX::CreateWICTextureFromFile(
        m_pDevice.Get(), m_pParent->GetCursorPathPNG().c_str(), nullptr,
        m_pCursorTexture.ReleaseAndGetAddressOf()))) {
    DirectX::CreateDDSTextureFromFile(
      m_pDevice.Get(), m_pParent->GetCursorPathDDS().c_str(), nullptr,
      m_pCursorTexture.ReleaseAndGetAddressOf());
  }

  cmrc::file file;
  try {
    file = cmrc::skyrim_plugin_resources::get_filesystem().open(
      "assets/cursor.png");
  } catch (std::exception& e) {
    auto dir =
      cmrc::skyrim_plugin_resources::get_filesystem().iterate_directory("");
    std::stringstream ss;
    ss << e.what() << std::endl << std::endl;
    ss << "Root directory contents is: " << std::endl;
    for (auto entry : dir)
      ss << entry.filename() << std::endl;
    throw std::runtime_error(ss.str());
  }

  DirectX::CreateWICTextureFromMemory(
    m_pDevice.Get(), reinterpret_cast<const uint8_t*>(file.begin()),
    file.size(), nullptr, m_pCursorTexture.ReleaseAndGetAddressOf());

  std::unique_lock<std::mutex> _(m_textureLock);

  if (!m_pTexture)
    CreateRenderTexture();

  for (const auto& entry :
       std::filesystem::directory_iterator("Data/Platform/Fonts/")) {
    std::filesystem::path path = entry.path();

    if (path.extension().string() != ".spritefont")
      continue;

    spdlog::info("Font has been added - " + entry.path().stem().string());

    std::wstring_convert<std::codecvt_utf8_utf16<wchar_t>> converter;

    auto widestrFontPath =
      converter.from_bytes(static_cast<std::string>(path.string()));

    const wchar_t* fontPath = widestrFontPath.c_str();

    m_pFonts[entry.path().stem().string()] =
      std::make_unique<DirectX::SpriteFont>(m_pDevice.Get(), fontPath);
  }
}

void DX11RenderHandler::GetViewRect(CefRefPtr<CefBrowser> browser,
                                    CefRect& rect)
{
  std::scoped_lock _(m_createLock);

  rect = CefRect(0, 0, m_width, m_height);
}

/*
  Thornswood #6882. A popup, which is how Chromium shows the list of a
  select: the market stall's item and price lists, the drop box's pack, the
  board's destinations, the journal's friends and every other one.

  Drawn offscreen, the page comes to OnPaint as PET_VIEW and an open popup
  comes apart from it, as PET_POPUP, at the place OnPopupSize gave. Only
  PET_VIEW used to be drawn, so a select took the click and opened its list,
  and the list was never put on the screen: on Main the stall's item and
  currency lists "did not open" while its price and count boxes worked.

  So while a popup is open the page's last picture is kept, and every paint
  of either puts the page in the texture with the popup over it, cut to the
  page. CEF already sends the mouse and the keys over the popup's place to
  the popup. Opening and closing one asks CEF for the page again
  (Invalidate), so the picture under the popup is the page as it is, and the
  page as it is goes back when the list closes.
*/
void DX11RenderHandler::OnPopupShow(CefRefPtr<CefBrowser> browser, bool show)
{
  m_frame.PopupShow(show);
  // Opening and closing one asks CEF for the page again, so the picture
  // under the popup is the page as it is.
  if (browser)
    browser->GetHost()->Invalidate(PET_VIEW);
}

void DX11RenderHandler::OnPopupSize(CefRefPtr<CefBrowser> browser,
                                    const CefRect& rect)
{
  PageFrame::Rect r;
  r.x = rect.x;
  r.y = rect.y;
  r.width = rect.width;
  r.height = rect.height;
  m_frame.PopupSize(r);
}

// CEF's UI thread. Only keeps the picture (PageFrame); nothing here touches
// the GPU, so a paint never queues work for a frame that has not come.
void DX11RenderHandler::OnPaint(CefRefPtr<CefBrowser> browser,
                                PaintElementType type,
                                const RectList& dirtyRects, const void* buffer,
                                int width, int height)
{
  const auto bytes = static_cast<const uint8_t*>(buffer);

  if (type == PET_POPUP) {
    if (m_frame.Popup(bytes, width, height) ==
          PageFrame::PopupPaint::NeedPage &&
        browser)
      browser->GetHost()->Invalidate(PET_VIEW);
    return;
  }

  if (type == PET_VIEW && width > 0 && height > 0 &&
      static_cast<uint32_t>(width) == m_width &&
      static_cast<uint32_t>(height) == m_height) {
    std::vector<PageFrame::Rect> changed;
    changed.reserve(dirtyRects.size());
    for (const auto& r : dirtyRects)
      changed.push_back({ r.x, r.y, r.width, r.height });
    m_frame.Page(bytes, static_cast<uint32_t>(width),
                 static_cast<uint32_t>(height), changed);
  }
}

// What changed of the page since the last frame, into the page's texture, on
// the immediate context. Called from Render with m_textureLock held. A new
// texture takes the whole page.
void DX11RenderHandler::Upload()
{
  const bool took = m_frame.Take(
    m_width, m_height, !m_pTexture,
    [&](const uint8_t* pixels, size_t pitch, const PageFrame::Rect& at) {
      // Made only once a picture of this size is waiting, so a new texture is
      // never drawn before it holds one.
      if (!m_pTexture)
        CreateRenderTexture();
      if (!m_pTexture)
        return false;

      D3D11_BOX box;
      box.left = static_cast<UINT>(at.x);
      box.top = static_cast<UINT>(at.y);
      box.right = static_cast<UINT>(at.x + at.width);
      box.bottom = static_cast<UINT>(at.y + at.height);
      box.front = 0;
      box.back = 1;
      m_pImmediateContext->UpdateSubresource(m_pTexture.Get(), 0, &box, pixels,
                                             static_cast<UINT>(pitch), 0);
      return true;
    });

  // Thornswood #3129: when the page first has a picture to draw, so the
  // log says how long the game's own menu picture was the only one up.
  static bool firstPictureTold = false;
  if (took && !firstPictureTold) {
    firstPictureTold = true;
    spdlog::info("browser (tilted): the page drew its first picture "
                 "({}x{}), shown: {}",
                 m_width, m_height, Visible() ? "yes" : "no");
  }
}

// Thornswood #9329: the part of the game's own frame the page asked for, into
// a file, before the page is drawn over it. The file takes its name only once
// it is whole, so whoever reads it never has half of one.
void DX11RenderHandler::KeepPortrait()
{
  const auto asked = Portrait().Take();
  if (!asked)
    return;

  Microsoft::WRL::ComPtr<ID3D11RenderTargetView> pView;
  m_pImmediateContext->OMGetRenderTargets(1, pView.ReleaseAndGetAddressOf(),
                                          nullptr);
  if (!pView)
    return;
  Microsoft::WRL::ComPtr<ID3D11Resource> pFrame;
  pView->GetResource(pFrame.ReleaseAndGetAddressOf());
  Microsoft::WRL::ComPtr<ID3D11Texture2D> pFrameTexture;
  if (FAILED(pFrame.As(&pFrameTexture)))
    return;

  D3D11_TEXTURE2D_DESC desc;
  pFrameTexture->GetDesc(&desc);
  const auto box = asked->Pixels(desc.Width, desc.Height);
  const D3D11_BOX part{ box.left, box.top, 0, box.right, box.bottom, 1 };
  desc.Width = box.right - box.left;
  desc.Height = box.bottom - box.top;
  desc.MipLevels = desc.ArraySize = 1;
  desc.Usage = D3D11_USAGE_DEFAULT;
  desc.BindFlags = 0;
  desc.CPUAccessFlags = 0;
  desc.MiscFlags = 0;

  Microsoft::WRL::ComPtr<ID3D11Texture2D> pPart;
  auto hr =
    m_pDevice->CreateTexture2D(&desc, nullptr, pPart.ReleaseAndGetAddressOf());
  const auto unfinished = asked->path + L".tmp";
  if (SUCCEEDED(hr)) {
    m_pImmediateContext->CopySubresourceRegion(pPart.Get(), 0, 0, 0, 0,
                                               pFrameTexture.Get(), 0, &part);
    hr = DirectX::SaveWICTextureToFile(m_pImmediateContext.Get(), pPart.Get(),
                                       GUID_ContainerFormatJpeg,
                                       unfinished.c_str());
  }
  std::error_code error;
  if (SUCCEEDED(hr))
    std::filesystem::rename(unfinished, asked->path, error);
  if (FAILED(hr) || error)
    spdlog::warn("the character's picture could not be kept: {:#x} {}",
                 static_cast<uint32_t>(hr), error.message());
}

void DX11RenderHandler::GetRenderTargetSize()
{
  Microsoft::WRL::ComPtr<ID3D11RenderTargetView> pRenderTargetView;

  m_pImmediateContext->OMGetRenderTargets(
    1, pRenderTargetView.ReleaseAndGetAddressOf(), nullptr);
  if (pRenderTargetView) {
    Microsoft::WRL::ComPtr<ID3D11Resource> pSrcResource;
    pRenderTargetView->GetResource(pSrcResource.ReleaseAndGetAddressOf());

    if (pSrcResource) {
      Microsoft::WRL::ComPtr<ID3D11Texture2D> pSrcBuffer;
      pSrcResource.As(&pSrcBuffer);

      D3D11_TEXTURE2D_DESC desc;
      pSrcBuffer->GetDesc(&desc);

      if ((m_width != desc.Width || m_height != desc.Height) && m_pParent) {
        m_width = desc.Width;
        m_height = desc.Height;

        DXGI_SWAP_CHAIN_DESC chain{};
        if (SUCCEEDED(m_pRenderer->GetSwapChain()->GetDesc(&chain)))
          PagePointer::SetPage(chain.OutputWindow, m_width, m_height);

        if (isCreateLock) {
          // We now know the size of the viewport, we can let CEF get it
          m_createLock.unlock();
          isCreateLock = false;
        }

        {
          std::unique_lock<std::mutex> _(m_textureLock);

          m_pTexture.Reset();
          m_pTextureView.Reset();
        }

        if (m_pParent->GetBrowser())
          m_pParent->GetBrowser()->GetHost()->WasResized();
      }
    }
  }
}

void DX11RenderHandler::CreateRenderTexture()
{
  D3D11_TEXTURE2D_DESC textDesc;
  textDesc.Width = m_width;
  textDesc.Height = m_height;
  textDesc.MipLevels = textDesc.ArraySize = 1;
  textDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  textDesc.SampleDesc.Count = 1;
  textDesc.SampleDesc.Quality = 0;
  // Written a part at a time (Upload), which a dynamic texture cannot be.
  textDesc.Usage = D3D11_USAGE_DEFAULT;
  textDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  textDesc.CPUAccessFlags = 0;
  textDesc.MiscFlags = 0;

  if (FAILED(m_pDevice->CreateTexture2D(&textDesc, nullptr,
                                        m_pTexture.ReleaseAndGetAddressOf())))
    return;

  D3D11_SHADER_RESOURCE_VIEW_DESC sharedResourceViewDesc = {};
  sharedResourceViewDesc.Format = textDesc.Format;
  sharedResourceViewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
  sharedResourceViewDesc.Texture2D.MipLevels = 1;

  if (FAILED(m_pDevice->CreateShaderResourceView(
        m_pTexture.Get(), &sharedResourceViewDesc,
        m_pTextureView.ReleaseAndGetAddressOf())))
    return;
}
}
