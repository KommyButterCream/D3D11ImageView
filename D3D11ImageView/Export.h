#pragma once

// DLL을 빌드할 때는 내보내고, 사용하는 프로그램에서는 가져온다.
#if defined(D3D11IMAGEVIEW_EXPORTS)
#define D3D11IMAGEVIEW_API __declspec(dllexport)
#else
#define D3D11IMAGEVIEW_API __declspec(dllimport)
#endif
