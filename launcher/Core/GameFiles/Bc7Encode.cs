// ((Triforce, 12-05) BC7 encoding of one block, for TextureRecolor: the Character page dyes textures in their own format, and
// some it dyes are BC7 (Linkle's adult iris, Mt_EyeIris_Linkle_Adult_Alb). Mode 6 only: one subset, RGBA endpoints of 7 bits and
// a P-bit each, 4-bit indexes. The endpoints lie on the block's principal axis, are fitted once more by least squares, and
// every P-bit pair is tried; the one with the least error is kept. Mode 6 alone is enough for the smooth pictures dyed here
// (measured in LogicTests against Bc7.Decode); it is not a general-purpose encoder.
namespace Triforce.Core.GameFiles;

public static class Bc7Encode
{
    static readonly int[] W4 = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

    /// <summary>16 texels (RGBA8, rows of 4) to one 16-byte BC7 block.</summary>
    public static byte[] EncodeBlock(ReadOnlySpan<byte> texels)
    {
        if (texels.Length < 64) throw new ArgumentException("a BC7 block is 16 texels");
        Span<float> px = stackalloc float[64];
        for (var i = 0; i < 64; i++) px[i] = texels[i];

        // the principal axis (power iteration on the covariance of the four channels)
        Span<float> mean = stackalloc float[4];
        for (var i = 0; i < 16; i++) for (var c = 0; c < 4; c++) mean[c] += px[i * 4 + c] / 16f;
        Span<float> cov = stackalloc float[16];
        for (var i = 0; i < 16; i++)
            for (var a = 0; a < 4; a++)
                for (var b = 0; b < 4; b++) cov[a * 4 + b] += (px[i * 4 + a] - mean[a]) * (px[i * 4 + b] - mean[b]);
        Span<float> axis = stackalloc float[4] { 1, 1, 1, 0.5f };
        Span<float> next = stackalloc float[4];
        for (var it = 0; it < 12; it++)
        {
            for (var a = 0; a < 4; a++) { next[a] = 0; for (var b = 0; b < 4; b++) next[a] += cov[a * 4 + b] * axis[b]; }
            var len = MathF.Sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2] + next[3] * next[3]);
            if (len < 1e-6f) { axis[0] = axis[1] = axis[2] = 0.5f; axis[3] = 0; break; }
            for (var a = 0; a < 4; a++) axis[a] = next[a] / len;
        }
        float lo = float.MaxValue, hi = float.MinValue;
        for (var i = 0; i < 16; i++)
        {
            var d = 0f;
            for (var c = 0; c < 4; c++) d += (px[i * 4 + c] - mean[c]) * axis[c];
            lo = Math.Min(lo, d); hi = Math.Max(hi, d);
        }
        Span<float> e0 = stackalloc float[4], e1 = stackalloc float[4];
        for (var c = 0; c < 4; c++) { e0[c] = mean[c] + axis[c] * lo; e1[c] = mean[c] + axis[c] * hi; }

        var best = long.MaxValue;
        Span<int> bestQ = stackalloc int[8];
        Span<int> bestIdx = stackalloc int[16];
        int bestP0 = 0, bestP1 = 0;
        Span<int> q = stackalloc int[8];
        Span<int> idx = stackalloc int[16];
        Span<float> f0 = stackalloc float[4], f1 = stackalloc float[4];
        for (var p0 = 0; p0 < 2; p0++)
            for (var p1 = 0; p1 < 2; p1++)
            {
                e0.CopyTo(f0); e1.CopyTo(f1);
                for (var pass = 0; pass < 2; pass++)
                {
                    for (var c = 0; c < 4; c++) { q[c] = Quant(f0[c], p0); q[4 + c] = Quant(f1[c], p1); }
                    var err = Indexes(px, q, p0, p1, idx);
                    if (err < best) { best = err; q.CopyTo(bestQ); idx.CopyTo(bestIdx); bestP0 = p0; bestP1 = p1; }
                    if (pass == 1 || !Refit(px, idx, f0, f1)) break;
                }
            }

        // (texel 0's index is written with 3 bits: its top bit must be 0, so the ends swap when it is not)
        if (bestIdx[0] >= 8)
        {
            for (var c = 0; c < 4; c++) (bestQ[c], bestQ[4 + c]) = (bestQ[4 + c], bestQ[c]);
            (bestP0, bestP1) = (bestP1, bestP0);
            for (var i = 0; i < 16; i++) bestIdx[i] = 15 - bestIdx[i];
        }
        var block = new byte[16];
        var w = new BitWriter(block);
        w.Write(1 << 6, 7);   // (mode 6)
        for (var c = 0; c < 4; c++) { w.Write(bestQ[c], 7); w.Write(bestQ[4 + c], 7); }
        w.Write(bestP0, 1); w.Write(bestP1, 1);
        for (var i = 0; i < 16; i++) w.Write(bestIdx[i], i == 0 ? 3 : 4);
        return block;
    }

    /// <summary>An 8-bit endpoint value to 7 bits for a P-bit: the 7 bits whose (q &lt;&lt; 1 | p) is nearest.</summary>
    static int Quant(float v, int p) => Math.Clamp((int)MathF.Round((v - p) / 2f), 0, 127);

    /// <summary>Each texel's nearest of the 16 colours between the endpoints; the total squared error.</summary>
    static long Indexes(ReadOnlySpan<float> px, ReadOnlySpan<int> q, int p0, int p1, Span<int> idx)
    {
        Span<int> pal = stackalloc int[64];
        for (var k = 0; k < 16; k++)
            for (var c = 0; c < 4; c++)
            {
                int a = q[c] << 1 | p0, b = q[4 + c] << 1 | p1;
                pal[k * 4 + c] = ((64 - W4[k]) * a + W4[k] * b + 32) >> 6;
            }
        long total = 0;
        for (var i = 0; i < 16; i++)
        {
            long bd = long.MaxValue; var bi = 0;
            for (var k = 0; k < 16; k++)
            {
                long d = 0;
                for (var c = 0; c < 4; c++) { var x = (long)(pal[k * 4 + c] - px[i * 4 + c]); d += x * x; }
                if (d < bd) { bd = d; bi = k; }
            }
            idx[i] = bi; total += bd;
        }
        return total;
    }

    /// <summary>The endpoints that best fit these indexes (least squares); false when the indexes do not span the ends.</summary>
    static bool Refit(ReadOnlySpan<float> px, ReadOnlySpan<int> idx, Span<float> f0, Span<float> f1)
    {
        float aa = 0, ab = 0, bb = 0;
        Span<float> ax = stackalloc float[4], bx = stackalloc float[4];
        for (var i = 0; i < 16; i++)
        {
            float t = W4[idx[i]] / 64f, s = 1 - t;
            aa += s * s; ab += s * t; bb += t * t;
            for (var c = 0; c < 4; c++) { ax[c] += s * px[i * 4 + c]; bx[c] += t * px[i * 4 + c]; }
        }
        var det = aa * bb - ab * ab;
        if (MathF.Abs(det) < 1e-6f) return false;
        for (var c = 0; c < 4; c++)
        {
            f0[c] = Math.Clamp((bb * ax[c] - ab * bx[c]) / det, 0, 255);
            f1[c] = Math.Clamp((aa * bx[c] - ab * ax[c]) / det, 0, 255);
        }
        return true;
    }

    ref struct BitWriter
    {
        readonly Span<byte> b;
        int pos;
        public BitWriter(Span<byte> block) { b = block; pos = 0; }
        public void Write(int v, int n)
        {
            for (var i = 0; i < n; i++, pos++) if (((v >> i) & 1) != 0) b[pos >> 3] |= (byte)(1 << (pos & 7));
        }
    }
}
