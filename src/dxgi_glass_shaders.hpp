#pragma once

inline constexpr auto DxgiGlassShaders = R"hlsl(
Texture2D<float4> Source : register(t0);
Texture2D<float4> Previous : register(t1);

cbuffer Dimensions : register(b0) {
    int2 sourceSize;
    int2 sampleSize;
    int2 surfaceSize;
    int light;
    int horizontal;
};

float4 Vertex(uint index : SV_VertexID) : SV_Position {
    return float4(index == 1 ? 3.0 : -1.0, index == 2 ? -3.0 : 1.0, 0.0, 1.0);
}

float4 Downsample(float4 position : SV_Position) : SV_Target {
    const int2 pixel = int2(position.xy);
    const float2 scale = float2(sourceSize) / sampleSize;
    const float2 first = pixel * scale;
    const float2 last = (pixel + 1) * scale;
    float3 sum = 0;
    for (int y = int(first.y); y < min(sourceSize.y, int(ceil(last.y))); ++y) {
        const float weightY = min(last.y, y + 1.0) - max(first.y, float(y));
        for (int x = int(first.x); x < min(sourceSize.x, int(ceil(last.x))); ++x) {
            const float weightX = min(last.x, x + 1.0) - max(first.x, float(x));
            sum += Source.Load(int3(x, y, 0)).rgb * (weightX * weightY);
        }
    }
    return float4(sum / (scale.x * scale.y), 1);
}

int3 Bytes(int2 location) {
    return int3(round(Source.Load(int3(location, 0)).rgb * 255.0));
}

float4 MarkChanged(float4 position : SV_Position) : SV_Target {
    const int2 pixel = int2(position.xy);
    const int3 previous = int3(round(Previous.Load(int3(pixel, 0)).rgb * 255.0));
    const int3 difference = abs(Bytes(pixel) - previous);
    clip(float(max(difference.r, max(difference.g, difference.b))) - 1.5);
    return 0;
}

float4 SmallBlur(float4 position : SV_Position) : SV_Target {
    const int2 pixel = int2(position.xy);
    const int radius = max(1, sampleSize.y / 8);
    int3 sum = 0;
    for (int offset = -radius; offset <= radius; ++offset) {
        const int2 delta = horizontal ? int2(offset, 0) : int2(0, offset);
        sum += Bytes(clamp(pixel + delta, int2(0, 0), sampleSize - 1));
    }
    return float4(float3(sum / (radius * 2 + 1)) / 255.0, 1);
}

int3 Mix(int3 a, int3 b, int weight) {
    return (a * (256 - weight) + b * weight) >> 8;
}

int3 SampleBackdrop(float2 location) {
    const int2 fixedPoint = int2(saturate(location) * (sampleSize - 1) * 256);
    const int2 nearPoint = fixedPoint >> 8;
    const int2 farPoint = min(nearPoint + 1, sampleSize - 1);
    const int2 fraction = fixedPoint & 255;
    const int3 top = Mix(Bytes(nearPoint), Bytes(int2(farPoint.x, nearPoint.y)), fraction.x);
    const int3 bottom = Mix(Bytes(int2(nearPoint.x, farPoint.y)), Bytes(farPoint), fraction.x);
    return Mix(top, bottom, fraction.y);
}

float Falloff(float distance, float bezel) {
    const float slope = saturate(1 - distance / bezel);
    return slope * slope;
}

int Luma(int3 pixel) {
    return (pixel.r * 54 + pixel.g * 183 + pixel.b * 19) >> 8;
}

float4 Glass(float4 position : SV_Position) : SV_Target {
    const float2 pixel = floor(position.xy);
    const float2 inverseSize = 1.0 / max(1, surfaceSize - 1);
    const float2 fromFarEdge = surfaceSize - 1 - pixel;
    const float bezel = max(3.0, surfaceSize.y * 0.23);
    const float glintWidth = max(1.5, surfaceSize.y * 0.032);
    const float topBend = Falloff(pixel.y, bezel);
    const float bottomBend = Falloff(fromFarEdge.y, bezel);
    const float leftBend = Falloff(pixel.x, bezel);
    const float rightBend = Falloff(fromFarEdge.x, bezel);
    const float nx = pixel.x * inverseSize.x;
    const float sampleX = nx + (leftBend - rightBend) * bezel * 0.78 * inverseSize.x;
    const float sampleY = 1 - pixel.y * inverseSize.y - 0.23 * topBend + 0.18 * bottomBend;
    const int3 refracted = SampleBackdrop(float2(sampleX, sampleY));
    const int gray = Luma(refracted);
    const int3 tint = light ? int3(245, 248, 252) : int3(24, 29, 36);
    const int3 highlight = light ? int3(255, 255, 255) : int3(212, 231, 251);
    const int3 glass = Mix(Mix(refracted, gray.xxx, 25), tint, light ? 52 : 131);
    const int luma = Luma(glass);
    const int contrast = light ? max(0, 131 - luma) : min(0, 101 - luma);
    const float glintFalloff = glintWidth * 2.4;
    const float topGlint = Falloff(abs(pixel.y - glintWidth), glintFalloff);
    const float bottomGlint = Falloff(abs(fromFarEdge.y - glintWidth), glintFalloff);
    const int rim = int(topGlint * (116 - 44 * nx) + bottomGlint * (24 + 28 * nx) +
                        leftBend * 36 + rightBend * 21);
    const float seam = Falloff(pixel.y, glintWidth * 0.9);
    const int finish = contrast - int(22 * seam + 7 * bottomBend);
    return float4(float3(Mix(clamp(glass + finish, 0, 255), highlight, rim)) / 255.0, 1);
}
)hlsl";
