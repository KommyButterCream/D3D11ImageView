# D3D11ImageView

[English](README.md) · **한국어**

![C++20](https://img.shields.io/badge/C%2B%2B20-00599C?style=flat-square&logo=cplusplus&logoColor=white)
![Direct3D 11](https://img.shields.io/badge/Direct3D%2011-107C41?style=flat-square)
![HLSL](https://img.shields.io/badge/HLSL-107C41?style=flat-square)
![GPU Rendering](https://img.shields.io/badge/GPU%20Rendering-107C41?style=flat-square)
![ROI](https://img.shields.io/badge/ROI-07689F?style=flat-square)
[![MIT License](https://img.shields.io/badge/License-MIT-238636?style=flat-square)](LICENSE.txt)

D3D11ImageView는 Win32 자식 창에 GPU 가속 이미지 뷰어를 삽입하는 라이브러리입니다. 픽셀 버퍼와 Direct3D 11 텍스처를 표시하고 확대·이동, 오버레이, 관심 영역(ROI) 편집을 지원합니다.

## 주요 기능과 API

| API | 역할 |
|---|---|
| [ImageView](D3D11ImageView/ImageView.h) | 대화형 뷰어나 영상 표시 전용 창을 만듭니다. |
| [TexturePoolTypes](D3D11ImageView/TexturePoolTypes.h) | 등록한 풀의 공유 텍스처 슬롯과 프레임을 식별합니다. |
| [ROI](D3D11ImageView/ROI.h) · [ROITypes](D3D11ImageView/ROITypes.h) | 이미지에 표시하고 편집할 영역을 정의합니다. |

## 요구 사항

- Windows 10 또는 11 x64 및 Windows SDK
- Visual Studio 2026의 **C++를 사용한 데스크톱 개발** 워크로드, C++20 및 MSVC v145
- 렌더링 또는 캡처 시 Direct3D 11을 지원하는 그래픽 장치
- 별도 외부 SDK 설치나 사용자 환경변수 설정은 필요하지 않습니다.

## 빌드

이름이 `Module`인 폴더 아래에 `D3D11ImageView`과 다음 의존 저장소를 나란히 배치하세요. [Core](https://github.com/KommyButterCream/Core) · [D3D11Engine](https://github.com/KommyButterCream/D3D11Engine)

```text
Module/
├─ Core/
├─ D3D11Engine/
└─ D3D11ImageView/
```

솔루션에는 Git에서 제외된 로컬 테스트 호스트도 포함되어 있습니다. 새로 복제한 환경에서는 아래 라이브러리 프로젝트를 직접 빌드하세요.

저장소 루트에서 **VS 2026용 개발자 PowerShell**을 열어 [D3D11ImageView/D3D11ImageView.vcxproj](D3D11ImageView/D3D11ImageView.vcxproj)을 빌드합니다.

```powershell
msbuild D3D11ImageView\D3D11ImageView.vcxproj /p:Configuration=Release /p:Platform=x64 /p:PreferredToolArchitecture=x64
```

**빌드 결과** · `bin/x64/Release/D3D11ImageView.dll`

디버그 빌드는 명령과 출력 경로에서 `Release`를 `Debug`로 바꾸세요.

## 사용 방법

출력 폴더의 `D3D11ImageView.lib`를 링크하고 `D3D11ImageView.dll`을 앱 실행 파일 옆에 배치합니다.

1. 부모 창의 UI 스레드에서 `Create` 또는 `CreateDisplayOnly`에 부모 `HWND`와 클라이언트 영역 좌표를 전달합니다.
2. CPU 버퍼는 `SetImageBGRA8` 또는 `SetImageGray8`로 전달합니다. 영상 스트림은 공유 텍스처 풀을 한 번 등록한 뒤 프레임마다 `SubmitTextureFrame`을 호출합니다.
3. 프레임 공급을 중단하고 등록한 풀이 있다면 해제한 뒤 UI 스레드에서 `Destroy`를 호출합니다. [셰이더 소스](D3D11ImageView/ImageShaderSource.h)는 라이브러리에 포함됩니다.

## 관련 프로젝트

[HoloLink](https://github.com/KommyButterCream/HoloLink) · [ClientSession.cpp](https://github.com/KommyButterCream/HoloLink/blob/main/src/HoloLink.Runtime/ClientSession.cpp)

HoloLink 클라이언트에서 디코딩한 프레임을 표시할 전용 창을 만드는 예입니다.

## 라이선스

[MIT](LICENSE.txt) · Copyright (c) 2026 RYLYNN
