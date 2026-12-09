/*
  LibISDB
  Copyright(c) 2017-2020 DBCTRADO

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
*/

/**
 @file   VideoRenderer_VMR7.cpp
 @brief  VMR-7 映像レンダラ
 @author DBCTRADO
*/


#include "../../../../LibISDBPrivate.hpp"
#include "../../../../LibISDBWindows.hpp"
#include "VideoRenderer_VMR7.hpp"
#include <ddraw.h>
/*
#define D3D_OVERLOADS
#include <d3d.h>
*/
#include "../DirectShowUtilities.hpp"
#include "../../../../Base/DebugDef.hpp"


namespace LibISDB::DirectShow
{


bool VideoRenderer_VMR7::Initialize(
	IGraphBuilder *pGraphBuilder, IPin *pInputPin, HWND hwndRender, HWND hwndMessageDrain)
{
	if (pGraphBuilder == nullptr) {
		SetHRESULTError(E_POINTER);
		return false;
	}

	HRESULT hr;

	hr = ::CoCreateInstance(
		CLSID_VideoMixingRenderer, nullptr, CLSCTX_INPROC_SERVER,
		IID_PPV_ARGS(m_Renderer.GetPP()));
	if (FAILED(hr)) {
		SetHRESULTError(hr, LIBISDB_STR("No se pudo crear la instancia de VMR."));
		return false;
	}

	IVMRFilterConfig *pFilterConfig;
	hr = m_Renderer.QueryInterface(&pFilterConfig);
	if (FAILED(hr)) {
		m_Renderer.Release();
		SetHRESULTError(hr, LIBISDB_STR("No se pudo obtener IVMRFilterConfig."));
		return false;
	}
#ifdef LIBISDB_IMAGE_MIXER_VMR7_SUPPORT
	pFilterConfig->SetNumberOfStreams(1);
#endif
	pFilterConfig->SetRenderingMode(VMRMode_Windowless);
	pFilterConfig->Release();

	IVMRMixerControl *pMixerControl;
	if (SUCCEEDED(m_Renderer.QueryInterface(&pMixerControl))) {
		DWORD MixingPref;

		pMixerControl->GetMixingPrefs(&MixingPref);
		MixingPref = (MixingPref & ~MixerPref_DecimateMask) | MixerPref_NoDecimation;
		pMixerControl->SetMixingPrefs(MixingPref);
		pMixerControl->Release();
	}

	IVMRWindowlessControl *pWindowlessControl;
	hr = m_Renderer.QueryInterface(&pWindowlessControl);
	if (FAILED(hr)) {
		m_Renderer.Release();
		SetHRESULTError(hr, LIBISDB_STR("No se pudo obtener IVMRWindowlessControl."));
		return false;
	}
	pWindowlessControl->SetVideoClippingWindow(hwndRender);
	pWindowlessControl->SetBorderColor(RGB(0, 0, 0));
	pWindowlessControl->SetAspectRatioMode(VMR_ARMODE_NONE);
	RECT rc;
	::GetClientRect(hwndRender, &rc);
	pWindowlessControl->SetVideoPosition(nullptr, &rc);
	pWindowlessControl->Release();

	hr = pGraphBuilder->AddFilter(m_Renderer.Get(), L"VMR7");
	if (FAILED(hr)) {
		m_Renderer.Release();
		SetHRESULTError(hr, LIBISDB_STR("No se pudo agregar VMR al grafo de filtros."));
		return false;
	}

	RendererGraphGuard GraphGuard(pGraphBuilder, m_Renderer.Get());

	IFilterGraph2 *pFilterGraph2;
	hr = pGraphBuilder->QueryInterface(IID_PPV_ARGS(&pFilterGraph2));
	if (FAILED(hr)) {
		m_Renderer.Release();
		SetHRESULTError(hr, LIBISDB_STR("No se pudo obtener IFilterGraph2."));
		return false;
	}
	hr = pFilterGraph2->RenderEx(pInputPin, AM_RENDEREX_RENDERTOEXISTINGRENDERERS, nullptr);
	pFilterGraph2->Release();
	if (FAILED(hr)) {
		m_Renderer.Release();
		SetHRESULTError(hr, LIBISDB_STR("No se pudo construir el renderizador de video."));
		return false;
	}

	m_GraphBuilder = pGraphBuilder;
	m_hwndRender = hwndRender;

	GraphGuard.Dismiss();

	return true;
}


bool VideoRenderer_VMR7::SetVideoPosition(
	int SourceWidth, int SourceHeight, const RECT &SourceRect,
	const RECT &DestRect,const RECT &WindowRect)
{
	if (!m_Renderer)
		return false;

	IVMRWindowlessControl *pWindowlessControl;
	HRESULT hr;

	hr = m_Renderer.QueryInterface(&pWindowlessControl);
	if (FAILED(hr))
		return false;

	RECT rcSrc, rcDest;
	LONG Width, Height;

	if (SUCCEEDED(pWindowlessControl->GetNativeVideoSize(&Width, &Height, nullptr, nullptr))) {
		if (SourceWidth > 0 && SourceHeight > 0) {
			rcSrc = MapRect(SourceRect, Width, SourceWidth, Height, SourceHeight);
		} else {
			rcSrc = SourceRect;
		}
		if (m_Crop1088To1080 && Height == 1088) {
			rcSrc.top    = ::MulDiv(rcSrc.top,    1080, 1088);
			rcSrc.bottom = ::MulDiv(rcSrc.bottom, 1080, 1088);
		}
	} else {
		rcSrc = SourceRect;
	}

	rcDest = DestRect;
	::OffsetRect(&rcDest, WindowRect.left, WindowRect.top);

	pWindowlessControl->SetVideoPosition(&rcSrc, &rcDest);
	pWindowlessControl->Release();

	::InvalidateRect(m_hwndRender, nullptr, TRUE);

	return true;
}


bool VideoRenderer_VMR7::GetDestPosition(ReturnArg<RECT> Rect)
{
	bool OK = false;

	if (m_Renderer && Rect) {
		IVMRWindowlessControl *pWindowlessControl;

		if (SUCCEEDED(m_Renderer.QueryInterface(&pWindowlessControl))) {
			OK = SUCCEEDED(pWindowlessControl->GetVideoPosition(nullptr, &*Rect));
			pWindowlessControl->Release();
		}
	}

	return OK;
}


COMMemoryPointer<> VideoRenderer_VMR7::GetCurrentImage()
{
	BYTE *pDib = nullptr;

	if (m_Renderer) {
		IVMRWindowlessControl *pWindowlessControl;

		if (SUCCEEDED(m_Renderer.QueryInterface(&pWindowlessControl))) {
			if (FAILED(pWindowlessControl->GetCurrentImage(&pDib)))
				pDib = nullptr;
			pWindowlessControl->Release();
		}
	}

	return COMMemoryPointer<>(pDib);
}


bool VideoRenderer_VMR7::RepaintVideo(HWND hwnd, HDC hdc)
{
	bool OK = false;

	if (m_Renderer) {
		IVMRWindowlessControl *pWindowlessControl;

		if (SUCCEEDED(m_Renderer.QueryInterface(&pWindowlessControl))) {
			if (SUCCEEDED(pWindowlessControl->RepaintVideo(hwnd, hdc)))
				OK = true;
			pWindowlessControl->Release();
		}
	}

	return OK;
}


bool VideoRenderer_VMR7::DisplayModeChanged()
{
	bool OK = false;

	if (m_Renderer) {
		IVMRWindowlessControl *pWindowlessControl;

		if (SUCCEEDED(m_Renderer.QueryInterface(&pWindowlessControl))) {
			if (SUCCEEDED(pWindowlessControl->DisplayModeChanged()))
				OK = true;
			pWindowlessControl->Release();
		}
	}

	return OK;
}


bool VideoRenderer_VMR7::SetVisible(bool Visible)
{
	// ウィンドウを再描画させる
	if (m_hwndRender != nullptr)
		return ::InvalidateRect(m_hwndRender, nullptr, TRUE) != FALSE;
	return false;
}


} // namespace LibISDB::DirectShow
