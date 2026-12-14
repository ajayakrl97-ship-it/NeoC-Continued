// The Neo RR project's guide decode shader (rr_cpp.cpp, port step 3): larp-rr's UNPACK_HLSL
// (rickestrickster/larp 92d655d, crates/larp-gpu/src/dlssrr.rs, GPL-3.0) as it is, except that the three
// textures of the C++ module's own (hit distance, scene colour before transparency, RT normal+roughness)
// are read as unordered views (u0..u2: they rest in the unordered access state) and the outputs are u3..u8.
// Its constants: 40 dwords, laid out as HLSL packs them (rr_cpp.cpp UnpackConstants).
#pragma once

namespace larp::app::rr_cpp {

inline constexpr const char* kUnpackHlsl = R"(
cbuffer Params : register(b0) {
    uint Width;
    uint Height;
    // bit 0: HasHit, bit 1: HasSpecMv, bit 2: HasCamera, bit 3: DepthInverted,
    // bit 4: HasDepth, bit 5: GuideFilter, bit 6: UseEnvBrdf, bit 7: HasPreTrans,
    // bit 8: HasRtNormRough (post-clearcoat/puddle/decal RT G-buffer from Srv s1+88)
    // bit 9: ReactClean (Neo RR: lone reactive pixels dropped, see react_at below)
    uint Flags;
    float ReactMax;     // Neo RR: the reactive mask's ceiling (was _pad0)
    float2 MvScale;
    float2 InvMvScale;
    float NearP;
    float FarP;
    float InvSx;
    float InvSy;
    float3 CamRight;
    float _pad1;
    float3 CamUp;
    float _pad2;
    float3 CamBack;
    float _pad3;
    float4 PrevM0;
    float4 PrevM1;
    float4 PrevM2;
    float4 PrevM3;
};

Texture2D<float4> gRT0           : register(t0);
Texture2D<float4> gRT1           : register(t1);
Texture2D<float4> gRT2           : register(t2);
Texture2D<float>  gDepth         : register(t3);
Texture2D<float2> gMotionVectors : register(t4);
Texture2D<float4> gColor         : register(t5);

RWTexture2D<float4> gHitSnap     : register(u0);
RWTexture2D<float4> gPreTrans    : register(u1);
RWTexture2D<float4> gRtNormRough : register(u2);

RWTexture2D<float4> gDiffuseAlbedo       : register(u3);
RWTexture2D<float4> gSpecularAlbedo      : register(u4);
RWTexture2D<float4> gNormalRoughness     : register(u5);
RWTexture2D<float>  gSpecularHitDistance : register(u6);
RWTexture2D<float2> gSpecularMvec        : register(u7);
RWTexture2D<float>  gReactiveMask        : register(u8);

float srgb_to_linear(float c) {
    return (c <= 0.04045f) ? (c / 12.92f) : pow(max((c + 0.055f) / 1.055f, 0.0f), 2.4f);
}

float3 decode_oct24_xyz(float3 v) {
    uint b0 = (uint)(v.x * 255.0f + 0.5f);
    uint b1 = (uint)(v.y * 255.0f + 0.5f);
    uint b2 = (uint)(v.z * 255.0f + 0.5f);
    uint packed24 = b0 | (b1 << 8u) | (b2 << 16u);
    float qx = (float)(packed24 & 0xfffu) * (2.0f / 4095.0f) - 1.0f;
    float qy = (float)((packed24 >> 12u) & 0xfffu) * (2.0f / 4095.0f) - 1.0f;
    float qz = (1.0f - abs(qx)) - abs(qy);
    float qt = saturate(-qz);
    qx += (qx >= 0.0f) ? -qt : qt;
    qy += (qy >= 0.0f) ? -qt : qt;
    float3 n = float3(qx, qy, qz);
    float len2 = dot(n, n);
    return (len2 > 1e-8f) ? (n * rsqrt(len2)) : float3(0.0f, 0.0f, 1.0f);
}

void load_normal_roughness(int2 coord, bool use_rt_nr, out float3 n_res, out float r_res) {
    if (use_rt_nr) {
        float4 nr = gRtNormRough[coord];
        if ((nr.x + nr.y + nr.z + nr.w) > 0.0f) {
            n_res = decode_oct24_xyz(nr.xyz);
            r_res = saturate(nr.w);
            return;
        }
    }
    float4 rt1 = gRT1.Load(int3(coord, 0));
    n_res = decode_oct24_xyz(rt1.yzw);
    r_res = saturate(1.0f - rt1.x);
}

float3 env_brdf_approx(float3 f0, float roughness, float ndotv) {
    float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
    float4 c1 = float4( 1.0f,  0.0425f,  1.04f, -0.04f);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28f * ndotv)) * r.x + r.y;
    float2 ab = float2(-1.04f, 1.04f) * a004 + r.zw;
    float micro_occ = saturate(16.5f * (f0.x + f0.y + f0.z));
    return saturate(f0 * ab.x + ab.y * micro_occ);
}

// Neo RR: how much the transparency pass (glass, water, particles) changed a pixel, 0..1 (larp-rr's formula).
float react_at(int2 q) {
    float3 c_after = gColor.Load(int3(q, 0)).rgb;
    float3 c_before = gPreTrans[q].rgb;
    float3 diff = abs(c_after - c_before);
    float peak_diff = max(diff.x, max(diff.y, diff.z));
    float peak_col = max(max(c_after.x, max(c_after.y, c_after.z)), max(c_before.x, max(c_before.y, c_before.z)));
    return saturate((peak_diff / (peak_col + 0.05f) - 0.03f) * 1.6f);
}

[numthreads(8, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= Width || dtid.y >= Height) {
        return;
    }
    int3 p = int3(dtid.xy, 0);
    float4 rt0 = gRT0.Load(p);
    float4 rt2 = gRT2.Load(p);

    float3 diffuse = float3(srgb_to_linear(rt0.x), srgb_to_linear(rt0.y), srgb_to_linear(rt0.z));

    float3 u = 1.0f - rt2.xyz * rt2.xyz;
    float3 f0 = saturate(1.0f - u * u);

    float ndc_x = ((float(dtid.x) + 0.5f) / float(Width)) * 2.0f - 1.0f;
    float ndc_y = 1.0f - ((float(dtid.y) + 0.5f) / float(Height)) * 2.0f;
    float3 ray_unnorm = (ndc_x * InvSx) * CamRight + (ndc_y * InvSy) * CamUp - CamBack;
    float3 ray_dir = normalize(ray_unnorm);

    float d_hw = ((Flags & 16u) != 0u) ? gDepth.Load(p) : 0.0f;
    float rz = ((Flags & 8u) != 0u) ? d_hw : (1.0f - d_hw);
    bool valid_depth = ((Flags & 16u) != 0u) && ((Flags & 4u) != 0u) && (rz > 1e-6f) && isfinite(rz);
    bool use_rt_nr = ((Flags & 256u) != 0u) && valid_depth;

    float3 n;
    float roughness;
    load_normal_roughness(int2(dtid.xy), use_rt_nr, n, roughness);

    float z_lin = valid_depth ? ((NearP * FarP) / (NearP + rz * (FarP - NearP))) : 0.0f;
    float3 pos_c = z_lin * ray_unnorm;
    float inv_w2 = 2.0f / float(Width);
    float inv_h2 = 2.0f / float(Height);

    float3 n_out = n;
    float3 n_macro = n;
    float r_out = roughness;
    float flat_w = 1.0f;
    if ((Flags & 32u) != 0u && valid_depth) {
        float plane_eps = max(z_lin * 0.015f, 0.025f);
        float3 n_sum = n * 2.0f;
        float r_sum = roughness * 2.0f;
        float w_sum = 2.0f;
        int2 max_xy = int2(int(Width) - 1, int(Height) - 1);
        [unroll]
        for (int dy = -1; dy <= 1; ++dy) {
            [unroll]
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0) {
                    continue;
                }
                int2 q = clamp(int2(dtid.xy) + int2(dx, dy), int2(0, 0), max_xy);
                float dq = gDepth.Load(int3(q, 0));
                float rzq = ((Flags & 8u) != 0u) ? dq : (1.0f - dq);
                if (rzq > 1e-6f && isfinite(rzq)) {
                    float zq = (NearP * FarP) / (NearP + rzq * (FarP - NearP));
                    float q_ndc_x = (float(q.x) + 0.5f) * inv_w2 - 1.0f;
                    float q_ndc_y = 1.0f - (float(q.y) + 0.5f) * inv_h2;
                    float3 pos_q = zq * ((q_ndc_x * InvSx) * CamRight + (q_ndc_y * InvSy) * CamUp - CamBack);
                    float dp = abs(dot(n, pos_q - pos_c));
                    if (dp < plane_eps) {
                        float3 nq;
                        float rq;
                        load_normal_roughness(q, (Flags & 256u) != 0u, nq, rq);
                        float ndot = dot(n, nq);
                        if (ndot > 0.72f) {
                            float wz = 1.0f - (dp / plane_eps);
                            float wn = saturate((ndot - 0.72f) / 0.28f);
                            float ws = (dx == 0 || dy == 0) ? 1.0f : 0.707f;
                            float w = wz * wn * ws;
                            n_sum += nq * w;
                            r_sum += rq * w;
                            w_sum += w;
                        }
                    }
                }
            }
        }
        float3 n_avg = n_sum / w_sum;
        float n_len = length(n_avg);
        float3 n_filt = (n_len > 1e-4f) ? (n_avg / n_len) : n;
        float r_filt = r_sum / w_sum;
        float toksvig = saturate((1.0f - n_len) / max(n_len, 0.25f));
        float toksvig_excess = max(toksvig - 0.01f, 0.0f);
        float r_toksvig = sqrt(saturate(r_filt * r_filt + toksvig_excess * 0.15f));
        float ndotv_filt = saturate(dot(n_filt, -ray_dir));
        float grazing = saturate((0.85f - ndotv_filt) / 0.55f);
        float alias_w = saturate(toksvig * 14.0f);
        float filt_w = saturate(max(grazing * 0.96f, alias_w * 0.85f));
        n_macro = n_filt;
        n_out = normalize(lerp(n, n_filt, filt_w));
        r_out = lerp(roughness, r_toksvig, filt_w);
        flat_w = saturate((n_len - 0.92f) / 0.07f);
    }

    float3 spec = f0;
    if ((Flags & 64u) != 0u && (Flags & 4u) != 0u && max(f0.x, max(f0.y, f0.z)) > 1e-4f) {
        float ndotv = max(saturate(dot(n_macro, -ray_dir)), 0.03f);
        float3 env_spec = env_brdf_approx(f0, r_out, ndotv);
        float fresnel_keep = saturate((0.82f - r_out) / 0.25f);
        spec = lerp(f0, env_spec, fresnel_keep);
    }

    float hit_d = 64.0f;
    if ((Flags & 1u) != 0u && r_out < 0.48f) {
        int2 half_max = int2(max(int(Width >> 1u) - 1, 0), max(int(Height >> 1u) - 1, 0));
        int2 full_max = int2(int(Width) - 1, int(Height) - 1);
        int2 hc = clamp(int2(dtid.xy >> 1u), int2(0, 0), half_max);
        float plane_eps = valid_depth ? max(z_lin * 0.04f, 0.08f) : 1e9f;
        float inv_d_sum = 0.0f;
        float w_total = 0.0f;
        [unroll]
        for (int dy = -2; dy <= 2; ++dy) {
            [unroll]
            for (int dx = -2; dx <= 2; ++dx) {
                int2 q = clamp(hc + int2(dx, dy), int2(0, 0), half_max);
                float raw_hit = gHitSnap[q].x;
                if (isfinite(raw_hit)) {
                    float d = abs(raw_hit);
                    if (d > 0.001f) {
                        float d_clamped = clamp(d, 0.12f, 64.0f);
                        float w = (dx == 0 && dy == 0) ? 3.0f : (1.0f / (1.0f + 0.5f * float(dx * dx + dy * dy)));
                        if (valid_depth && (dx != 0 || dy != 0)) {
                            int2 fq = clamp(q * 2, int2(0, 0), full_max);
                            float dq = gDepth.Load(int3(fq, 0));
                            float rzq = ((Flags & 8u) != 0u) ? dq : (1.0f - dq);
                            if (rzq > 1e-6f && isfinite(rzq)) {
                                float zq = (NearP * FarP) / (NearP + rzq * (FarP - NearP));
                                float fq_ndc_x = (float(fq.x) + 0.5f) * inv_w2 - 1.0f;
                                float fq_ndc_y = 1.0f - (float(fq.y) + 0.5f) * inv_h2;
                                float3 pos_q = zq * ((fq_ndc_x * InvSx) * CamRight + (fq_ndc_y * InvSy) * CamUp - CamBack);
                                float dp = abs(dot(n_macro, pos_q - pos_c));
                                float wz = saturate(1.0f - dp / plane_eps);
                                float3 nq;
                                float rq;
                                load_normal_roughness(fq, (Flags & 256u) != 0u, nq, rq);
                                float wn = saturate((dot(n_macro, nq) - 0.5f) / 0.5f);
                                w *= (0.05f + 0.95f * wz * wn);
                            } else {
                                w *= 0.05f;
                            }
                        }
                        inv_d_sum += w / d_clamped;
                        w_total += w;
                    }
                }
            }
        }
        if (w_total > 0.0f && inv_d_sum > 1e-6f) {
            float h_dist = clamp(w_total / inv_d_sum, 0.12f, 64.0f);
            float gloss_w = saturate((0.48f - r_out) / 0.12f);
            hit_d = lerp(64.0f, h_dist, gloss_w);
        }
    }

    float react = 0.0f;
    if ((Flags & 128u) != 0u) {
        react = react_at(p.xy);
        // Neo RR: glass and water cover areas; lone pixels that change in the transparency pass (sparkle on
        // opaque ceilings and walls next to glass) are noise. Kept only where the 3x3 around agrees:
        // inside an area 1x, along an edge ~1x, a corner ~0.67x, a lone pixel ~0.17x.
        if ((Flags & 512u) != 0u && react > 0.0f) {
            int2 max_xy = int2(int(Width) - 1, int(Height) - 1);
            float sum = 0.0f;
            [unroll] for (int dy = -1; dy <= 1; ++dy) {
                [unroll] for (int dx = -1; dx <= 1; ++dx) {
                    sum += react_at(clamp(p.xy + int2(dx, dy), int2(0, 0), max_xy));
                }
            }
            react = min(react, sum * (1.5f / 9.0f));
        }
        react *= ReactMax;
    }

    float2 surf_mv_raw = gMotionVectors.Load(p);
    float2 spec_mv_raw = surf_mv_raw;
    if ((Flags & 2u) != 0u && valid_depth && hit_d > 0.001f && r_out < 0.55f) {
        float3 rel_pos = z_lin * ray_unnorm;
        float4 prev_surf_clip = rel_pos.x * PrevM0 + rel_pos.y * PrevM1 + rel_pos.z * PrevM2 + PrevM3;
        float4 prev_virt_clip;
        bool is_sky = (hit_d >= 9000.0f);
        if (is_sky) {
            prev_virt_clip = ray_dir.x * PrevM0 + ray_dir.y * PrevM1 + ray_dir.z * PrevM2;
        } else {
            float3 rel_virt = rel_pos + ray_dir * hit_d;
            prev_virt_clip = rel_virt.x * PrevM0 + rel_virt.y * PrevM1 + rel_virt.z * PrevM2 + PrevM3;
        }
        if (prev_surf_clip.w > 1e-4f && prev_virt_clip.w > 1e-4f) {
            float2 prev_surf_ndc = prev_surf_clip.xy / prev_surf_clip.w;
            float2 prev_surf_px = float2((prev_surf_ndc.x * 0.5f + 0.5f) * float(Width),
                                         (0.5f - prev_surf_ndc.y * 0.5f) * float(Height));
            float2 prev_virt_ndc = prev_virt_clip.xy / prev_virt_clip.w;
            float2 prev_virt_px = float2((prev_virt_ndc.x * 0.5f + 0.5f) * float(Width),
                                         (0.5f - prev_virt_ndc.y * 0.5f) * float(Height));
            float2 surf_mv_px = surf_mv_raw * MvScale;
            float2 parallax_px = prev_virt_px - prev_surf_px;
            float max_delta = float(Width) * 0.35f;
            if (all(isfinite(parallax_px)) && dot(parallax_px, parallax_px) <= max_delta * max_delta) {
                float spec_w = saturate((0.55f - r_out) / 0.25f) * flat_w;
                float2 out_mv_px = surf_mv_px + parallax_px * spec_w;
                spec_mv_raw = out_mv_px * InvMvScale;
            }
        }
    }

    gDiffuseAlbedo[dtid.xy]       = float4(diffuse, 1.0f);
    gSpecularAlbedo[dtid.xy]      = float4(spec, 1.0f);
    gNormalRoughness[dtid.xy]     = float4(n_out, r_out);
    gSpecularHitDistance[dtid.xy] = hit_d;
    gSpecularMvec[dtid.xy]        = spec_mv_raw;
    gReactiveMask[dtid.xy]        = react;
}
)";

// The debug view's tiles (F11 "guides"): the guides at render size as a 3 x 2 grid, each tile the whole
// picture shrunk: diffuse albedo, specular albedo, normals (as colours) / roughness, hit distance (log hue,
// 0.12 m red to 64 m blue), reactive mask.
inline constexpr const char* kTilesHlsl = R"(
RWTexture2D<float4> gDiffuse  : register(u0);
RWTexture2D<float4> gSpecular : register(u1);
RWTexture2D<float4> gNormRough: register(u2);
RWTexture2D<float>  gHit      : register(u3);
RWTexture2D<float>  gReactive : register(u4);
RWTexture2D<float4> gTiles    : register(u5);

float3 hue(float h) {
    return saturate(abs(frac(h + float3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    gTiles.GetDimensions(w, h);
    if (id.x >= w || id.y >= h) return;
    uint tx = min(id.x * 3 / w, 2u), ty = min(id.y * 2 / h, 1u);
    uint2 src = uint2(min((id.x - tx * w / 3) * 3, w - 1), min((id.y - ty * h / 2) * 2, h - 1));
    uint tile = ty * 3 + tx;
    float3 c;
    if (tile == 0) c = gDiffuse[src].rgb;
    else if (tile == 1) c = gSpecular[src].rgb;
    else if (tile == 2) c = gNormRough[src].xyz * 0.5 + 0.5;
    else if (tile == 3) c = gNormRough[src].www;
    else if (tile == 4) c = hue(saturate(log2(max(gHit[src], 0.12) / 0.12) / log2(64.0 / 0.12)) * 0.66);
    else c = gReactive[src].xxx;
    gTiles[id.xy] = float4(c, 1.0);
}
)";

}  // namespace larp::app::rr_cpp
