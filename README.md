# D3D11ImageView

**English** · [한국어](README.ko.md)

![C++20](https://img.shields.io/badge/C%2B%2B20-00599C?style=flat-square&logo=cplusplus&logoColor=white)
![Direct3D 11](https://img.shields.io/badge/Direct3D%2011-107C41?style=flat-square)
![HLSL](https://img.shields.io/badge/HLSL-107C41?style=flat-square)
![GPU Rendering](https://img.shields.io/badge/GPU%20Rendering-107C41?style=flat-square)
![ROI](https://img.shields.io/badge/ROI-07689F?style=flat-square)
[![MIT License](https://img.shields.io/badge/License-MIT-238636?style=flat-square)](LICENSE.txt)

D3D11ImageView embeds a GPU-accelerated image viewer in a Win32 child window. It displays pixel buffers and Direct3D 11 textures, with zoom, pan, overlays and region of interest (ROI) editing.

## Features and API

| API | Purpose |
|---|---|
| [ImageView](D3D11ImageView/ImageView.h) | Create an interactive viewer or a display-only surface for video. |
| [TexturePoolTypes](D3D11ImageView/TexturePoolTypes.h) | Identify shared texture slots and frames in a registered pool. |
| [ROI](D3D11ImageView/ROI.h) · [ROITypes](D3D11ImageView/ROITypes.h) | Define regions for annotation and editing. |

## Requirements

- Windows 10 or 11 x64 and the Windows SDK
- Visual Studio 2026 with **Desktop development with C++**, C++20 and MSVC v145
- A Direct3D 11 capable graphics device for rendering or capture
- No additional third-party SDK or custom environment variable is required.

## Build

Clone the following dependencies alongside `D3D11ImageView` under a directory named `Module`. [Core](https://github.com/KommyButterCream/Core) · [D3D11Engine](https://github.com/KommyButterCream/D3D11Engine)

```text
Module/
├─ Core/
├─ D3D11Engine/
└─ D3D11ImageView/
```

The solution also references a local test host that is excluded from Git. Build the library project directly in a fresh checkout.

From the repository root, build [D3D11ImageView/D3D11ImageView.vcxproj](D3D11ImageView/D3D11ImageView.vcxproj) in **Developer PowerShell for VS 2026**.

```powershell
msbuild D3D11ImageView\D3D11ImageView.vcxproj /p:Configuration=Release /p:Platform=x64 /p:PreferredToolArchitecture=x64
```

**Output** · `bin/x64/Release/D3D11ImageView.dll`

For a debug build, replace `Release` with `Debug` in the command and output path.

## Integration

Link `D3D11ImageView.lib` from the output directory and place `D3D11ImageView.dll` next to the application executable.

1. On the parent window’s UI thread, call `Create` or `CreateDisplayOnly` with the parent `HWND` and client bounds.
2. Use `SetImageBGRA8` or `SetImageGray8` for CPU buffers. For a stream, register the shared texture pool once and call `SubmitTextureFrame` for each frame.
3. Stop producers, unregister the pool if used, then call `Destroy` on the UI thread. The [shader source](D3D11ImageView/ImageShaderSource.h) is embedded.

## Related project

[HoloLink](https://github.com/KommyButterCream/HoloLink) · [ClientSession.cpp](https://github.com/KommyButterCream/HoloLink/blob/main/src/HoloLink.Runtime/ClientSession.cpp)

See how the HoloLink client creates a display-only viewer for decoded frames.

## License

[MIT](LICENSE.txt) · Copyright (c) 2026 RYLYNN
