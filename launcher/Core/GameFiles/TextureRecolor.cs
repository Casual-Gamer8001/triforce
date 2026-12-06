// (Triforce, 11-29) Recolouring a texture of a BNTX file in place, for the Character page's Linkle: her outfit textures are ones
// the randomizer's colour tool cannot read (uncompressed, or BC1 / BC3 it does not edit), so the launcher dyes them itself, the
// way that tool does: the texels of a part are found by their colour band (a hue range, enough saturation), keep their shading
// (luminance relative to the band's median, brightness compressed toward the new colour as the tool's dye comes out), and
// take the new colour. Every mip level is dyed from its own texels with the same rule; a block none of whose texels changed
// keeps its bytes; the others are encoded again in the texture's own format (RGBA8, BC1, BC3's colour half, ASTC), so the file
// keeps its size and layout and only its pixels change. ((Triforce, 12-05) BC7 too, in its mode 6 (Bc7Encode): Linkle's adult iris
// is BC7; before, BC7 was refused and the caller left such a texture as it was.)
// A texture may also be given a new name of the same length (a copy only one model points at).
using System.Buffers.Binary;
using System.Text;

namespace Triforce.Core.GameFiles;

/// <summary>A part's colour band: hues from HueLo to HueHi degrees (wrapping past 360 when HueLo &gt; HueHi), saturation
/// from MinSat and value from MinVal (all 0-1), feathered at the edges so the dye has no hard border.</summary>
public sealed record ColorBand(float HueLo, float HueHi, float MinSat = 0.12f, float MinVal = 0.04f, float MaxVal = 1.01f)
{
    /// <summary>Where on the texture the part lies (rectangles in 0-1 texture space: x0, y0, x1, y1), when the texture is a
    /// sheet of several things that share colours (a face and a red tunic): null is anywhere.</summary>
    public float[][]? Rects { get; init; }

    /// <summary>Any colour at all (a texture that is all one part).</summary>
    public static readonly ColorBand All = new(0, 360, 0, 0);
}

public static class TextureRecolor
{
    /// <summary>Encodes one ASTC block (texels RGBA8, block width, height) to 16 bytes: AstcEncode.EncodeBlock, set by the
    /// caller. Without it an ASTC texture is refused.</summary>
    public delegate byte[] BlockEncoder(ReadOnlySpan<byte> texels, int blockWidth, int blockHeight);
    public static BlockEncoder? Astc;

    /// <summary>The texture recoloured: (the new BNTX bytes, the recoloured level 0 as RGBA8 for a preview, how many level-0
    /// texels changed). parts: each band and its colour (#rrggbb); a texel in two bands takes the first. newName: a name of the
    /// same length for a copy (null keeps the name).</summary>
    public static (byte[] Bntx, (int W, int H, byte[] Rgba) Preview, int Changed) Recolor(byte[] bntx, string texName,
        IReadOnlyList<(ColorBand Band, string Hex)> parts, string? newName = null)
    {
        var b = new Bntx(bntx);
        var t = b.Find(texName) ?? b.Textures[0];
        if (t.TileMode != 0) throw new NotSupportedException(texName + ": a linear texture");
        var kind = t.Format >> 8;
        if (!(kind is 0x0b or 0x1a or 0x1c or 0x20 || (kind is >= 0x2d and <= 0x3a && Astc != null)))
            throw new NotSupportedException(texName + ": " + Bntx.FormatName(t.Format) + " cannot be dyed here");
        var (bw, bh, bpb) = Bntx.BlockInfo(t.Format);
        var output = (byte[])bntx.Clone();

        // the band's reference brightness, from level 0
        var level0 = DecodeLevel(bntx, t, 0, out _);
        var targets = parts.Select(p => (p.Band, Lin: Lin3(p.Hex))).ToArray();
        var ym = new float[targets.Length];
        for (var k = 0; k < targets.Length; k++)
        {
            var ys = new List<float>();
            for (var i = 0; i < level0.Rgba.Length; i += 4)
                if (Weight(targets[k].Band, level0.Rgba, i, level0.W, level0.H) > 0.5f) ys.Add(Y(level0.Rgba, i));
            ys.Sort();
            ym[k] = ys.Count > 0 ? Math.Max(ys[ys.Count / 2], 1e-4f) : 0.1f;
        }

        (int, int, byte[]) preview = default;
        var changedTexels = 0;
        for (var level = 0; level < t.MipOffsets.Length; level++)
        {
            int w = Math.Max(1, t.Width >> level), h = Math.Max(1, t.Height >> level);
            var orig = level == 0 ? level0 : DecodeLevel(bntx, t, level, out _);
            var dyed = (byte[])orig.Rgba.Clone();
            var changed = new bool[w * h];
            for (var p = 0; p < w * h; p++)
            {
                var i = p * 4;
                for (var k = 0; k < targets.Length; k++)
                {
                    var wt = Weight(targets[k].Band, orig.Rgba, i, w, h);
                    if (wt <= 0) continue;
                    Dye(orig.Rgba, dyed, i, targets[k].Lin, ym[k], wt);
                    changed[p] = dyed[i] != orig.Rgba[i] || dyed[i + 1] != orig.Rgba[i + 1] || dyed[i + 2] != orig.Rgba[i + 2];
                    break;
                }
            }
            if (level == 0) { preview = (w, h, dyed); changedTexels = changed.Count(c => c); }
            if (!changed.Any(c => c)) continue;

            // encode the changed blocks, keep the others' bytes
            int wB = (w + bw - 1) / bw, hB = (h + bh - 1) / bh;
            var bhl = BlockLinear.MipBlockHeight(hB, t.BlockHeightLog2);
            var at = (int)t.MipOffsets[level];
            var size = (int)BlockLinear.Size(wB, hB, bpb, bhl);
            if (at <= 0 || at + size > output.Length) throw new InvalidDataException(texName + ": mip " + level + " lies outside the file");
            var linear = BlockLinear.Deswizzle(output.AsSpan(at, size), wB, hB, bpb, bhl);
            Parallel.For(0, hB, by =>
            {
                Span<byte> block = stackalloc byte[12 * 12 * 4];
                for (var bx = 0; bx < wB; bx++)
                {
                    var any = false;
                    for (var y = 0; y < bh && !any; y++)
                        for (var x = 0; x < bw && !any; x++)
                        {
                            int px = Math.Min(bx * bw + x, w - 1), py = Math.Min(by * bh + y, h - 1);
                            any = changed[py * w + px];
                        }
                    if (!any) continue;
                    for (var y = 0; y < bh; y++)
                        for (var x = 0; x < bw; x++)
                        {
                            int px = Math.Min(bx * bw + x, w - 1), py = Math.Min(by * bh + y, h - 1);
                            dyed.AsSpan((py * w + px) * 4, 4).CopyTo(block.Slice((y * bw + x) * 4, 4));
                        }
                    var dst = linear.AsSpan((by * wB + bx) * bpb, bpb);
                    var px16 = block[..(bw * bh * 4)];
                    switch (kind)
                    {
                        case 0x0b: px16[..4].CopyTo(dst); break;
                        case 0x1a: Bc1(px16, dst, true); break;
                        case 0x1c: Bc1(px16, dst[8..], false); break;   // (BC3: the alpha half stays: the dye leaves alpha alone)
                        case 0x20: Bc7Encode.EncodeBlock(px16).CopyTo(dst); break;
                        default: Astc!(px16, bw, bh).CopyTo(dst); break;
                    }
                }
            });
            BlockLinear.Swizzle(linear, output.AsSpan(at, size), wB, hB, bpb, bhl);
        }

        if (newName != null && newName != t.Name)
        {
            if (newName.Length != t.Name.Length) throw new ArgumentException("a new name must keep the length");
            ReplaceAll(output, t.Name, newName);
        }
        return (output, preview, changedTexels);
    }

    /// <summary>Every place a name is written, changed to another of the same length.</summary>
    public static int ReplaceAll(byte[] data, string from, string to)
    {
        byte[] f = Encoding.ASCII.GetBytes(from), n = Encoding.ASCII.GetBytes(to);
        var count = 0;
        for (var i = data.AsSpan().IndexOf(f); i >= 0;)
        {
            n.CopyTo(data, i); count++;
            var next = data.AsSpan(i + f.Length).IndexOf(f);
            i = next < 0 ? -1 : i + f.Length + next;
        }
        return count;
    }

    /// <summary>One mip level decoded to RGBA8 (as stored: no channel sources applied).</summary>
    public static (int W, int H, byte[] Rgba) DecodeLevel(byte[] bntx, BntxTexture t, int level, out byte[] linearBlocks)
    {
        var (bw, bh, bpb) = Bntx.BlockInfo(t.Format);
        int w = Math.Max(1, t.Width >> level), h = Math.Max(1, t.Height >> level);
        int wB = (w + bw - 1) / bw, hB = (h + bh - 1) / bh;
        var bhl = BlockLinear.MipBlockHeight(hB, t.BlockHeightLog2);
        var at = (int)t.MipOffsets[level];
        var size = (int)BlockLinear.Size(wB, hB, bpb, bhl);
        if (at <= 0 || at + size > bntx.Length) throw new InvalidDataException(t.Name + ": mip " + level + " lies outside the file");
        linearBlocks = BlockLinear.Deswizzle(bntx.AsSpan(at, size), wB, hB, bpb, bhl);
        var rgba = (t.Format >> 8) switch
        {
            >= 0x2d and <= 0x3a => GameFiles.Astc.Decompress(linearBlocks, w, h, bw, bh),
            0x1a => BlockCompression.Decode(linearBlocks, w, h, BlockCompression.Kind.BC1),
            0x1c => BlockCompression.Decode(linearBlocks, w, h, BlockCompression.Kind.BC3),
            0x20 => Bc7.Decode(linearBlocks, w, h),
            0x0b => linearBlocks,
            _ => throw new NotSupportedException(t.Name + ": " + Bntx.FormatName(t.Format)),
        };
        return (w, h, rgba);
    }

    // ---------------- the dye ----------------

    static readonly float[] ToLin = Enumerable.Range(0, 256).Select(i => { var x = i / 255f; return x <= 0.04045f ? x / 12.92f : MathF.Pow((x + 0.055f) / 1.055f, 2.4f); }).ToArray();
    static byte ToSrgb(float x)
    {
        x = Math.Clamp(x, 0, 1);
        var s = x <= 0.0031308f ? x * 12.92f : 1.055f * MathF.Pow(x, 1 / 2.4f) - 0.055f;
        return (byte)Math.Clamp((int)(s * 255 + 0.5f), 0, 255);
    }
    static float Y(byte[] p, int i) => 0.2126f * ToLin[p[i]] + 0.7152f * ToLin[p[i + 1]] + 0.0722f * ToLin[p[i + 2]];
    static float[] Lin3(string hex)
    {
        var c = Convert.FromHexString(hex.TrimStart('#'));
        return new[] { ToLin[c[0]], ToLin[c[1]], ToLin[c[2]] };
    }

    /// <summary>How much a texel belongs to a band (0-1).</summary>
    static float Weight(ColorBand band, byte[] p, int i, int texW, int texH)
    {
        if (band.Rects is { } rects)
        {
            var px = i / 4;
            float u = (px % texW + 0.5f) / texW, v = (px / texW + 0.5f) / texH;
            if (!rects.Any(r => u >= r[0] && u < r[2] && v >= r[1] && v < r[3])) return 0;
        }
        if (band.HueLo == 0 && band.HueHi >= 360 && band.MinSat <= 0 && band.MinVal <= 0) return 1;
        float r = p[i] / 255f, g = p[i + 1] / 255f, bl = p[i + 2] / 255f;
        float mx = Math.Max(r, Math.Max(g, bl)), mn = Math.Min(r, Math.Min(g, bl)), d = mx - mn;
        if (mx <= 0) return 0;
        float s = d / mx;
        float h = d <= 0 ? 0 : mx == r ? 60 * (((g - bl) / d + 6) % 6) : mx == g ? 60 * ((bl - r) / d + 2) : 60 * ((r - g) / d + 4);
        // hue inside the range, feathered 10 degrees outside it
        float lo = band.HueLo, hi = band.HueHi;
        float inside;
        if (hi - lo >= 360) inside = 1;
        else
        {
            float span = (hi - lo + 360) % 360, off = (h - lo + 360) % 360;
            float dist = off <= span ? 0 : Math.Min(off - span, 360 - off);
            inside = Math.Clamp(1 - dist / 10f, 0, 1);
        }
        float sat = band.MinSat <= 0 ? 1 : Math.Clamp((s - band.MinSat) / 0.06f + 0.5f, 0, 1);   // (no saturation floor: whites too)
        float val = Math.Clamp((mx - band.MinVal) / 0.04f + 0.5f, 0, 1) * Math.Clamp((band.MaxVal - mx) / 0.04f + 0.5f, 0, 1);
        return inside * sat * val;
    }

    /// <summary>A texel dyed: its luminance relative to the band's median (the shading) carried onto the colour, whose median
    /// brightness lands between the band's and the colour's (Ym^0.38 * Ty^0.62, as the colour tool's dye comes out).</summary>
    static void Dye(byte[] src, byte[] dst, int i, float[] target, float ym, float wt)
    {
        float ty = Math.Max(0.2126f * target[0] + 0.7152f * target[1] + 0.0722f * target[2], 1e-4f);
        float y = Y(src, i);
        float q = ym * MathF.Pow(ty / ym, 0.62f);
        float k = q / ty * (y / ym);
        for (var c = 0; c < 3; c++)
        {
            var o = ToLin[src[i + c]];
            dst[i + c] = ToSrgb(o + (target[c] * k - o) * wt);
        }
    }

    // ---------------- BC1 ----------------

    /// <summary>A BC1 colour block for 16 texels (RGBA8): endpoints along the colours' principal axis, refined once by least
    /// squares. punchThrough: texels with alpha under 128 take the transparent index (BC1's three-colour mode).</summary>
    static void Bc1(ReadOnlySpan<byte> px, Span<byte> dst, bool punchThrough)
    {
        Span<float> c = stackalloc float[48];
        Span<bool> clear = stackalloc bool[16];
        var anyClear = false;
        var n = 0;
        var mean = new float[3];
        for (var i = 0; i < 16; i++)
        {
            clear[i] = punchThrough && px[i * 4 + 3] < 128;
            anyClear |= clear[i];
            for (var k = 0; k < 3; k++) c[i * 3 + k] = px[i * 4 + k];
            if (clear[i]) continue;
            for (var k = 0; k < 3; k++) mean[k] += c[i * 3 + k];
            n++;
        }
        if (n == 0) { dst.Clear(); BinaryPrimitives.WriteUInt32LittleEndian(dst[4..], 0xFFFFFFFF); return; }
        for (var k = 0; k < 3; k++) mean[k] /= n;
        // principal axis (power iteration on the covariance)
        float cxx = 0, cxy = 0, cxz = 0, cyy = 0, cyz = 0, czz = 0;
        for (var i = 0; i < 16; i++)
        {
            if (clear[i]) continue;
            float x = c[i * 3] - mean[0], y = c[i * 3 + 1] - mean[1], z = c[i * 3 + 2] - mean[2];
            cxx += x * x; cxy += x * y; cxz += x * z; cyy += y * y; cyz += y * z; czz += z * z;
        }
        float ax = 1, ay = 1, az = 1;
        for (var it = 0; it < 8; it++)
        {
            float nx = cxx * ax + cxy * ay + cxz * az, ny = cxy * ax + cyy * ay + cyz * az, nz = cxz * ax + cyz * ay + czz * az;
            var len = MathF.Sqrt(nx * nx + ny * ny + nz * nz);
            if (len < 1e-6f) { ax = 0.577f; ay = 0.577f; az = 0.577f; break; }
            ax = nx / len; ay = ny / len; az = nz / len;
        }
        float lo = float.MaxValue, hi = float.MinValue;
        for (var i = 0; i < 16; i++)
        {
            if (clear[i]) continue;
            var d = (c[i * 3] - mean[0]) * ax + (c[i * 3 + 1] - mean[1]) * ay + (c[i * 3 + 2] - mean[2]) * az;
            lo = Math.Min(lo, d); hi = Math.Max(hi, d);
        }
        Span<float> e0 = stackalloc float[3], e1 = stackalloc float[3];
        for (var k = 0; k < 3; k++) { var a = k == 0 ? ax : k == 1 ? ay : az; e0[k] = mean[k] + a * hi; e1[k] = mean[k] + a * lo; }
        var three = anyClear;
        Span<int> idx = stackalloc int[16];
        for (var pass = 0; pass < 2; pass++)
        {
            // (keep e0 the one that quantises larger, so the indices below refer to e0 / e1 as Encode orders them)
            if (!three && To565(e0) < To565(e1)) for (var k = 0; k < 3; k++) (e0[k], e1[k]) = (e1[k], e0[k]);
            Encode(e0, e1, three, c, clear, idx, out var q0, out var q1);
            if (pass == 1 || three) { Write(dst, q0, q1, idx); return; }
            // least squares refit of the endpoints for these indices (four-colour mode: weights 0, 1/3, 2/3, 1)
            float aa = 0, ab = 0, bb = 0;
            Span<float> ax2 = stackalloc float[3], bx2 = stackalloc float[3];
            ax2.Clear(); bx2.Clear();
            for (var i = 0; i < 16; i++)
            {
                var wgt = idx[i] switch { 0 => 0f, 1 => 1f, 2 => 1 / 3f, _ => 2 / 3f };   // (index 1 = e1, 2 = 2/3 e0 + 1/3 e1, 3 = 1/3 e0 + 2/3 e1)
                float a = 1 - wgt, bq = wgt;
                aa += a * a; ab += a * bq; bb += bq * bq;
                for (var k = 0; k < 3; k++) { ax2[k] += a * c[i * 3 + k]; bx2[k] += bq * c[i * 3 + k]; }
            }
            var det = aa * bb - ab * ab;
            if (MathF.Abs(det) < 1e-6f) { Write(dst, q0, q1, idx); return; }
            for (var k = 0; k < 3; k++)
            {
                e0[k] = Math.Clamp((bb * ax2[k] - ab * bx2[k]) / det, 0, 255);
                e1[k] = Math.Clamp((aa * bx2[k] - ab * ax2[k]) / det, 0, 255);
            }
        }
    }

    static ushort To565(ReadOnlySpan<float> c) =>
        (ushort)((Math.Clamp((int)(c[0] * 31 / 255 + 0.5f), 0, 31) << 11) | (Math.Clamp((int)(c[1] * 63 / 255 + 0.5f), 0, 63) << 5) | Math.Clamp((int)(c[2] * 31 / 255 + 0.5f), 0, 31));
    static void From565(ushort v, Span<int> o)
    {
        int r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
        o[0] = (r << 3) | (r >> 2); o[1] = (g << 2) | (g >> 4); o[2] = (b << 3) | (b >> 2);
    }

    /// <summary>Endpoints quantised and ordered for the mode (four colours: c0 &gt; c1; three plus transparent: c0 &lt;= c1),
    /// and each texel's nearest palette entry.</summary>
    static void Encode(ReadOnlySpan<float> e0, ReadOnlySpan<float> e1, bool three, ReadOnlySpan<float> c, ReadOnlySpan<bool> clear, Span<int> idx, out ushort q0, out ushort q1)
    {
        q0 = To565(e0); q1 = To565(e1);
        if (!three && q0 < q1) (q0, q1) = (q1, q0);
        if (three && q0 > q1) (q0, q1) = (q1, q0);
        if (!three && q0 == q1)
        {
            // (one colour: four-colour mode needs c0 > c1)
            if (q0 > 0) q1 = (ushort)(q0 - 1); else q0 = 1;
        }
        Span<int> a = stackalloc int[3], b = stackalloc int[3];
        From565(q0, a); From565(q1, b);
        Span<int> pal = stackalloc int[12];
        for (var k = 0; k < 3; k++)
        {
            pal[k] = a[k]; pal[3 + k] = b[k];
            if (three) { pal[6 + k] = (a[k] + b[k] + 1) / 2; pal[9 + k] = 0; }
            else { pal[6 + k] = (2 * a[k] + b[k] + 1) / 3; pal[9 + k] = (a[k] + 2 * b[k] + 1) / 3; }
        }
        var count = three ? 3 : 4;
        for (var i = 0; i < 16; i++)
        {
            if (clear[i]) { idx[i] = 3; continue; }
            var best = 0; var bd = int.MaxValue;
            for (var j = 0; j < count; j++)
            {
                int dr = pal[j * 3] - (int)c[i * 3], dg = pal[j * 3 + 1] - (int)c[i * 3 + 1], db = pal[j * 3 + 2] - (int)c[i * 3 + 2];
                var dd = dr * dr * 3 + dg * dg * 4 + db * db * 2;
                if (dd < bd) { bd = dd; best = j; }
            }
            idx[i] = best;
        }
    }

    static void Write(Span<byte> dst, ushort q0, ushort q1, ReadOnlySpan<int> idx)
    {
        BinaryPrimitives.WriteUInt16LittleEndian(dst, q0);
        BinaryPrimitives.WriteUInt16LittleEndian(dst[2..], q1);
        uint bits = 0;
        for (var i = 0; i < 16; i++) bits |= (uint)(idx[i] & 3) << (2 * i);
        BinaryPrimitives.WriteUInt32LittleEndian(dst[4..], bits);
    }
}
