#pragma once

namespace D3D11ImageView
{
	// 실행 경로에 의존하지 않도록 셰이더 소스를 프로그램에 포함한다.
	inline constexpr char ImageShaderSource[] = R"hlsl(

struct VertexInput
{
	float2 position : POSITION;
	float2 texCoord : TEXCOORD0;
};

struct VertexOutput
{
	float4 position : SV_POSITION;
	float2 texCoord : TEXCOORD0;
	float2 overlayUV : TEXCOORD1;
};

cbuffer ImageTransformBuffer : register(b0)
{
	float2 imageScale;
	float2 imageOffset;

	float2 uvScale;
	float2 uvOffset;

	float2 overlayScale;
	float2 overlayOffset;
};

VertexOutput VSMain(VertexInput input)
{
	VertexOutput output;

	float2 position = input.position * imageScale + imageOffset;	

	output.position = float4(position, 0.0f, 1.0f);

	// 타일 Texture 내부의 원본 이미지 좌표
	output.texCoord = input.texCoord * uvScale + uvOffset;

	// 전체 이미지에 대응하는 Overlay 좌표
	output.overlayUV = input.texCoord * overlayScale + overlayOffset;

	return output;
}

Texture2D imageTexture : register(t0);
SamplerState imageSampler : register(s0);
Texture2D<uint> indexedOverlay : register(t1);
Texture2D<float> scalarOverlay : register(t2);
Texture1D<float4> overlayColorMap : register(t3);

cbuffer OverlayParameterBuffer : register(b1)
{
	float overlayOpacity;
	float overlayMinValue;
	float overlayMaxValue;
	uint grayImage;
};

float4 PSMain(VertexOutput input) : SV_TARGET
{
	return imageTexture.Sample(imageSampler, input.texCoord);
}

float4 PSGrayMain(VertexOutput input) : SV_TARGET
{
	// R8의 밝기를 RGB에 동일하게 적용
	float gray = imageTexture.Sample(imageSampler, input.texCoord).r;
	return float4(gray, gray, gray, 1.0f);
}

float4 ReadImageColor(float2 uv)
{
	float4 color = imageTexture.Sample(imageSampler, uv);

	return grayImage != 0 ? float4(color.rrr, 1.0f) : color;
}

float4 BlendOverlay(float4 imageColor, float4 overlayColor)
{
	float alpha = saturate(overlayColor.a * overlayOpacity);

	imageColor.rgb = lerp(imageColor.rgb, overlayColor.rgb, alpha);

	return imageColor;
}

// 클래스 번호를 정수 좌표로 읽고 ColorMap에서 해당 색상을 조회한다.
float4 PSIndexedOverlayMain(VertexOutput input) : SV_TARGET
{
	float4 imageColor = ReadImageColor(input.texCoord);

	uint width;
	uint height;

	indexedOverlay.GetDimensions(width, height);

	uint2 size = uint2(width, height);

	// UV가 1.0인 경계에서도 마지막 유효 픽셀을 선택한다.
	uint2 pixel = min(uint2(saturate(input.overlayUV) * size), size - 1);

	uint index = indexedOverlay.Load(int3(pixel, 0));

	float4 overlayColor = overlayColorMap.Load(int2(index, 0));

	return BlendOverlay(imageColor, overlayColor);
}

// 연속적인 측정값을 표시 범위로 정규화한 뒤 ColorMap을 보간한다.
float4 PSScalarOverlayMain(VertexOutput input) : SV_TARGET
{
	float4 imageColor = ReadImageColor(input.texCoord);

	float value = scalarOverlay.SampleLevel(imageSampler, input.overlayUV, 0.0f);

	// 유효하지 않은 측정값은 원본 색상을 유지한다.
	if (!isfinite(value))
	{
		return imageColor;
	}

	float range = overlayMaxValue - overlayMinValue;

	float normalized = saturate((value - overlayMinValue) / range);

	// 256개 색상의 첫 번째와 마지막 Texel 중심에 정확히 대응시킨다.
	float colorUV = (normalized * 255.0f + 0.5f) / 256.0f;

	float4 overlayColor = overlayColorMap.SampleLevel(imageSampler, colorUV, 0.0f);

	return BlendOverlay(imageColor, overlayColor);
}

// 디버그 테두리는 텍스처를 읽지 않고 초록색 사각형으로 그린다.
float4 PSWireMain(VertexOutput input) : SV_TARGET
{
    return float4(0.0f, 1.0f, 0.0f, 1.0f);
}

)hlsl";
}
