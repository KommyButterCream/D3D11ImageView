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
};

cbuffer ImageTransformBuffer : register(b0)
{
	float2 imageScale;
	float2 imageOffset;
	float2 uvScale;
	float2 uvOffset;
};

VertexOutput VSMain(VertexInput input)
{
	VertexOutput output;

	float2 position = input.position * imageScale + imageOffset;	

	output.position = float4(position, 0.0f, 1.0f);
	output.texCoord = input.texCoord * uvScale + uvOffset;

	return output;
}

Texture2D imageTexture : register(t0);
SamplerState imageSampler : register(s0);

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

// 디버그 테두리는 텍스처를 읽지 않고 초록색 사각형으로 그린다.
float4 PSWireMain(VertexOutput input) : SV_TARGET
{
    return float4(0.0f, 1.0f, 0.0f, 1.0f);
}

)hlsl";
}