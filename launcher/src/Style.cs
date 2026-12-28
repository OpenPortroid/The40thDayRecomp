using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;

namespace AO40Launcher
{
    // The game's menu language, shared by the launcher's screens: slanted plates (the options menu's items,
    // 14 degrees), a yellow selection arrow, worn stamps for titles
    // and the version, the options meter (thin upright ticks: a dim track, the bright part cut to the value),
    // a taped paper note for a row's description and the gamepad's own coloured buttons in the hints.
    sealed partial class LauncherForm
    {
        static readonly Color Signal = Color.FromArgb(255, 220, 18);
        static readonly Color Ochre = Color.FromArgb(214, 181, 94);
        static readonly Color Blood = Color.FromArgb(224, 16, 16);
        static readonly Color BloodInk = Color.FromArgb(26, 5, 4);    // text on the red
        static readonly Color Ember = Color.FromArgb(242, 163, 58);   // group captions
        static readonly Color NotePaper = Color.FromArgb(235, 226, 210);
        static readonly Color NoteInk = Color.FromArgb(23, 16, 12);
        static readonly Color NoteDim = Color.FromArgb(74, 53, 40);

        const float Slant = 0.25f; // tan(14 degrees)

        // A parallelogram in r: its top edge shifted right by the height's slant.
        static GraphicsPath SkewPath(RectangleF r)
        {
            float d = r.Height * Slant;
            var p = new GraphicsPath();
            p.AddPolygon(new[]
            {
                new PointF(r.X + d, r.Y), new PointF(r.Right, r.Y),
                new PointF(r.Right - d, r.Bottom), new PointF(r.X, r.Bottom),
            });
            return p;
        }

        static void FillSkew(Graphics g, Brush b, RectangleF r)
        {
            using (GraphicsPath p = SkewPath(r))
            {
                g.FillPath(b, p);
            }
        }

        static void FillSkew(Graphics g, Color c, RectangleF r)
        {
            using (var b = new SolidBrush(c))
            {
                FillSkew(g, b, r);
            }
        }

        // Paint strokes, built per size in device pixels (they are drawn many times a frame, the same few sizes).
        readonly Dictionary<string, Bitmap> strokes = new Dictionary<string, Bitmap>();

        void ClearStrokes()
        {
            foreach (Bitmap b in strokes.Values)
            {
                b.Dispose();
            }
            strokes.Clear();
        }

        // A stroke over the parallelogram in r: lit at the top edge, darker below, bristle streaks along it and a
        // worn outline. fadeOut: the right end runs dry in streaks; solid: opaque across; else it fades to a tint.
        void FillBrush(Graphics g, RectangleF r, bool fadeOut, bool solid, float opacity = 1)
        {
            if (opacity <= 0) return;
            int pw = Math.Max(4, (int)Math.Ceiling(r.Width * scale)), ph = Math.Max(4, (int)Math.Ceiling(r.Height * scale));
            string key = pw + "x" + ph + (fadeOut ? "f" : solid ? "s" : "t");
            Bitmap bmp;
            if (!strokes.TryGetValue(key, out bmp))
            {
                if (strokes.Count > 96)
                {
                    ClearStrokes();
                }
                bmp = MakeStroke(pw, ph, r.Height * Slant * scale, fadeOut, solid, scale);
                strokes[key] = bmp;
            }
            GraphicsState st = g.Save();
            g.InterpolationMode = InterpolationMode.Bilinear;
            g.PixelOffsetMode = PixelOffsetMode.Half;
            var dest = new RectangleF(r.X, r.Y, pw / scale, ph / scale);
            if (opacity >= 1)
            {
                g.DrawImage(bmp, dest);
            }
            else
            {
                using (var attributes = new ImageAttributes())
                {
                    attributes.SetColorMatrix(new ColorMatrix { Matrix33 = opacity });
                    var corners = new[] { dest.Location, new PointF(dest.Right, dest.Top), new PointF(dest.Left, dest.Bottom) };
                    g.DrawImage(bmp, corners, new RectangleF(0, 0, pw, ph), GraphicsUnit.Pixel, attributes);
                }
            }
            g.Restore(st);
        }

        static float Smooth01(float e0, float e1, float x)
        {
            float t = Math.Max(0, Math.Min(1, (x - e0) / (e1 - e0)));
            return t * t * (3 - 2 * t);
        }

        // Value noise along n samples: random steps every `step` samples, eased between (-1..1).
        static float[] Noise1(Random rnd, int n, float step)
        {
            int k = (int)Math.Ceiling(n / Math.Max(1f, step)) + 2;
            var knots = new float[k];
            for (int i = 0; i < k; i++)
            {
                knots[i] = (float)(rnd.NextDouble() * 2 - 1);
            }
            var v = new float[n];
            for (int i = 0; i < n; i++)
            {
                float p = i / Math.Max(1f, step);
                int a = (int)p;
                float t = p - a;
                t = t * t * (3 - 2 * t);
                v[i] = knots[a] + (knots[a + 1] - knots[a]) * t;
            }
            return v;
        }

        static Bitmap MakeStroke(int pw, int ph, float d, bool fadeOut, bool solid, float k)
        {
            var rnd = new Random(pw * 7919 + ph * 31 + (fadeOut ? 1 : solid ? 2 : 3));
            // Bristles: streaks along the stroke (a row each, ~1.5 px apart), a coarser wobble of the edges.
            float[] bristle = Noise1(rnd, ph, 1.4f * k);
            float[] bristle2 = Noise1(rnd, ph, 4f * k);
            float[] edgeL = Noise1(rnd, ph, 3f * k);
            float[] edgeR = Noise1(rnd, ph, 2.5f * k);
            float[] edgeT = Noise1(rnd, pw, 6f * k);
            float[] edgeB = Noise1(rnd, pw, 5f * k);
            float[] grainCol = Noise1(rnd, pw, 9f * k);
            var bmp = new Bitmap(pw, ph, PixelFormat.Format32bppArgb);
            BitmapData bd = bmp.LockBits(new Rectangle(0, 0, pw, ph), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
            var px = new byte[bd.Stride * ph];
            float jit = 0.9f * k;
            for (int y = 0; y < ph; y++)
            {
                float v = (y + 0.5f) / ph;
                float xl = d * (1 - v) + edgeL[y] * jit + jit;
                float xr = pw - d * v - jit - Math.Abs(edgeR[y]) * jit * 2.5f;
                float streak = 0.5f + 0.5f * (0.65f * bristle[y] + 0.35f * bristle2[y]); // 0..1
                // The row's own end when it runs dry.
                float dryEnd = 0.6f + 0.4f * streak;
                // Lit at the top, deeper below.
                float lift = Smooth01(0.28f, 0f, v) * 0.55f;
                float sink = Smooth01(0.55f, 1f, v) * 0.45f;
                float rowTone = 1 + 0.10f * bristle[y] + 0.05f * bristle2[y];
                for (int x = 0; x < pw; x++)
                {
                    float u = (x + 0.5f) / pw;
                    float cov = Math.Max(0, Math.Min(1, x + 0.5f - xl + 0.5f)) * Math.Max(0, Math.Min(1, xr - (x + 0.5f) + 0.5f));
                    float top = 0.6f * k + edgeT[x] * 0.7f * k, bottom = ph - 0.6f * k - Math.Abs(edgeB[x]) * 0.9f * k;
                    cov *= Math.Max(0, Math.Min(1, y + 1 - top)) * Math.Max(0, Math.Min(1, bottom - y));
                    if (cov <= 0)
                    {
                        continue;
                    }
                    float a;
                    if (solid)
                    {
                        a = 1f;
                    }
                    else if (fadeOut)
                    {
                        a = u < 0.55f ? 0.92f - 0.2f * u : 0.81f * (1 - Smooth01(0.55f, 1f, u) * 0.55f);
                        a *= 1 - Smooth01(dryEnd - 0.22f, dryEnd, u);
                    }
                    else
                    {
                        a = 0.9f - 0.55f * Smooth01(0f, 1f, u);
                        a *= 0.93f + 0.07f * streak;
                    }
                    float grain = (float)(rnd.NextDouble() - 0.5) * 0.07f + grainCol[x] * 0.03f;
                    float tone = rowTone + grain;
                    float cr = (30 + 22 * lift - 12 * sink) * tone;
                    float cg = (26 + 18 * lift) * tone;
                    float cb = (16 + 10 * lift) * tone;
                    // A brighter worn rim along the top edge.
                    if (y < top + 1.4f * k)
                    {
                        cr = Math.Min(255, cr + 20);
                        cg += 34;
                        cb += 26;
                    }
                    int i = y * bd.Stride + x * 4;
                    px[i] = (byte)Math.Max(0, Math.Min(255, cb));
                    px[i + 1] = (byte)Math.Max(0, Math.Min(255, cg));
                    px[i + 2] = (byte)Math.Max(0, Math.Min(255, cr));
                    px[i + 3] = (byte)Math.Max(0, Math.Min(255, a * cov * 255));
                }
            }
            System.Runtime.InteropServices.Marshal.Copy(px, 0, bd.Scan0, px.Length);
            bmp.UnlockBits(bd);
            return bmp;
        }

        // A field to type into or to press a key for: a dark slanted plate sunk into the screen (a shadow at its top
        // left), a hairline rim, a yellow notch at its left end; selected: a brighter rim; active (typing, waiting
        // for a key): a yellow rim and a yellow line under it.
        void FieldPlate(Graphics g, RectangleF r, bool selected, bool active)
        {
            FillSkew(g, Color.FromArgb(150, 0, 0, 0), new RectangleF(r.X - 1.5f, r.Y - 1.5f, r.Width, r.Height));
            FillSkew(g, TextBoxBack, r);
            float d = r.Height * Slant;
            // Inner shade along the top: the plate is cut into the screen.
            using (var b = new LinearGradientBrush(new RectangleF(r.X, r.Y, r.Width, r.Height * 0.5f + 1), Color.FromArgb(90, 0, 0, 0),
                       Color.FromArgb(0, 0, 0, 0), LinearGradientMode.Vertical))
            {
                FillSkew(g, b, new RectangleF(r.X + d * 0.5f, r.Y, r.Width - d * 0.5f, r.Height * 0.5f));
            }
            using (GraphicsPath p = SkewPath(r))
            using (var pen = new Pen(active ? Signal : selected ? Color.FromArgb(170, Paper) : Color.FromArgb(52, 255, 255, 255), active ? 1.6f : 1f))
            {
                g.DrawPath(pen, p);
            }
            // The notch: a short yellow slash at the left end.
            FillSkew(g, active || selected ? Signal : Color.FromArgb(150, Signal), new RectangleF(r.X + 3, r.Y + 3, 5 + d * (r.Height - 6) / r.Height, r.Height - 6));
            if (active)
            {
                Line(g, Signal, r.X + 2, r.Bottom + 3, r.Right - d - 2, r.Bottom + 3, 2f);
            }
        }

        // The options menu's yellow arrow before the lit row.
        static void RowArrow(Graphics g, float x, float cy, float opacity)
        {
            using (var p = new Pen(Color.FromArgb((int)(255 * opacity), Signal), 2.4f) { StartCap = LineCap.Square, EndCap = LineCap.Square, LineJoin = LineJoin.Miter })
            {
                g.DrawLines(p, new[] { new PointF(x, cy - 5), new PointF(x + 5, cy), new PointF(x, cy + 5) });
            }
        }

        // A small solid triangle pointing left (dir -1) or right (1): a choice's arrows.
        static void Tri(Graphics g, float cx, float cy, int dir, Color c)
        {
            using (var b = new SolidBrush(c))
            {
                g.FillPolygon(b, new[]
                {
                    new PointF(cx + dir * 4, cy), new PointF(cx - dir * 3, cy - 5), new PointF(cx - dir * 3, cy + 5),
                });
            }
        }

        // A worn edge: the rectangle's outline with small steady dents (seeded by the text, so it does not flicker).
        static PointF[] RoughRect(RectangleF r, int seed, float amp)
        {
            var rnd = new Random(seed);
            var pts = new List<PointF>();
            Action<PointF, PointF> edge = (a, b) =>
            {
                float len = (float)Math.Sqrt((b.X - a.X) * (b.X - a.X) + (b.Y - a.Y) * (b.Y - a.Y));
                int n = Math.Max(2, (int)(len / 7));
                float nx = -(b.Y - a.Y) / len, ny = (b.X - a.X) / len;
                for (int i = 0; i < n; i++)
                {
                    float t = (float)i / n;
                    float j = (float)(rnd.NextDouble() - 0.5) * amp;
                    pts.Add(new PointF(a.X + (b.X - a.X) * t + nx * j, a.Y + (b.Y - a.Y) * t + ny * j));
                }
            };
            var tl = new PointF(r.X, r.Y);
            var tr = new PointF(r.Right, r.Y);
            var br = new PointF(r.Right, r.Bottom);
            var bl = new PointF(r.X, r.Bottom);
            edge(tl, tr);
            edge(tr, br);
            edge(br, bl);
            edge(bl, tl);
            return pts.ToArray();
        }

        // Yellow capitals on a worn dark plate, turned by `angle` degrees about its
        // top left corner at (x, y). Returns the plate's size.
        SizeF Stamp(Graphics g, string text, Font font, float x, float y, float angle, float padX, float padY, float spacing)
        {
            float tw = CapsWidth(g, text, font, spacing);
            float th = font.Size * 0.78f;
            var plate = new RectangleF(0, 0, tw + padX * 2, th + padY * 2);
            GraphicsState st = g.Save();
            g.TranslateTransform(x, y);
            g.RotateTransform(angle);
            PointF[] edge = RoughRect(plate, text.GetHashCode(), 1.6f);
            using (var shadow = new SolidBrush(Color.FromArgb(140, 0, 0, 0)))
            {
                var sh = (PointF[])edge.Clone();
                for (int i = 0; i < sh.Length; i++)
                {
                    sh[i] = new PointF(sh[i].X + 3, sh[i].Y + 3.5f);
                }
                g.FillPolygon(shadow, sh);
            }
            using (var b = new SolidBrush(Color.FromArgb(156, Color.Black)))
            {
                g.FillPolygon(b, edge);
            }
            Caps(g, text, font, Signal, plate, spacing);
            g.Restore(st);
            return plate.Size;
        }

        // The options meter in r: ticks 2 wide every 6; the bright ones up to t of the width (the last one cut),
        // with a taller cap at the value.
        static void Meter(Graphics g, RectangleF r, float t, Color on, Color off)
        {
            t = Math.Max(0, Math.Min(1, t));
            const float tick = 2f, pitch = 6f;
            float cut = r.X + r.Width * t;
            using (var bOff = new SolidBrush(off))
            using (var bOn = new SolidBrush(on))
            {
                for (float x = r.X; x < r.Right - 0.5f; x += pitch)
                {
                    float w = Math.Min(tick, r.Right - x);
                    if (x + w <= cut)
                    {
                        g.FillRectangle(bOn, x, r.Y, w, r.Height);
                    }
                    else if (x < cut)
                    {
                        g.FillRectangle(bOn, x, r.Y, cut - x, r.Height);
                        g.FillRectangle(bOff, cut, r.Y, x + w - cut, r.Height);
                    }
                    else
                    {
                        g.FillRectangle(bOff, x, r.Y, w, r.Height);
                    }
                }
                if (t > 0)
                {
                    g.FillRectangle(bOn, cut - 1.5f, r.Y - 3, 3, r.Height + 6);
                }
            }
        }

        // A sheet of paper taped over the screen: the current row's title and description (and a line under a
        // dashed rule). Its height follows the text, up to maxH.
        void Note(Graphics g, RectangleF area, string title, string body, string meta, float maxH)
        {
            const float pad = 18;
            float w = area.Width;
            var tf = new StringFormat();
            SizeF ts = title == null ? SizeF.Empty : g.MeasureString(title.ToUpperInvariant(), fNoteTitle, (int)(w - pad * 2), tf);
            SizeF bs = string.IsNullOrEmpty(body) ? SizeF.Empty : g.MeasureString(body, fDesc, (int)(w - pad * 2), tf);
            float metaH = string.IsNullOrEmpty(meta) ? 0 : 30;
            float h = Math.Min(maxH, pad + ts.Height + (bs.Height > 0 ? (title == null ? 0 : 8) + bs.Height : 0) + metaH + pad);
            var paper = new RectangleF(0, 0, w, h);
            GraphicsState st = g.Save();
            g.TranslateTransform(area.X, area.Y);
            g.RotateTransform(0.6f);
            PointF[] edge = RoughRect(paper, 77, 1.4f);
            using (var shadow = new SolidBrush(Color.FromArgb(150, 0, 0, 0)))
            {
                var sh = (PointF[])edge.Clone();
                for (int i = 0; i < sh.Length; i++)
                {
                    sh[i] = new PointF(sh[i].X + 5, sh[i].Y + 7);
                }
                g.FillPolygon(shadow, sh);
            }
            using (var b = new SolidBrush(title == null ? Color.FromArgb(205, 194, 174) : NotePaper))
            {
                g.FillPolygon(b, edge);
            }
            float y = pad;
            if (title != null)
            {
                DrawText(g, title.ToUpperInvariant(), fNoteTitle, NoteInk, new RectangleF(pad, y, w - pad * 2, ts.Height + 2), tf);
                y += ts.Height + 8;
            }
            if (bs.Height > 0)
            {
                DrawText(g, body, fDesc, NoteInk, new RectangleF(pad, y, w - pad * 2, Math.Max(0, h - y - metaH - pad / 2)), tf);
                y += bs.Height;
            }
            if (metaH > 0)
            {
                float my = h - pad - 18;
                using (var dash = new Pen(Color.FromArgb(100, NoteInk), 1f) { DashStyle = DashStyle.Dash })
                {
                    g.DrawLine(dash, pad, my - 6, w - pad, my - 6);
                }
                DrawText(g, meta, fNoteMeta, NoteDim, new RectangleF(pad, my, w - pad * 2, 20),
                    new StringFormat { FormatFlags = StringFormatFlags.NoWrap, Trimming = StringTrimming.EllipsisCharacter });
            }
            // The tape at the top.
            g.TranslateTransform(w * 0.38f, -9);
            g.RotateTransform(-5);
            using (var tape = new SolidBrush(Color.FromArgb(110, 236, 226, 214)))
            {
                g.FillRectangle(tape, 0, 0, 70, 20);
            }
            g.Restore(st);
        }

        // A gamepad button in its own colour (A green, B red, X blue, Y yellow), 22 across, its left at x.
        void PadGlyph(Graphics g, float x, float cy, string letter)
        {
            Color c = letter == "A" ? Color.FromArgb(70, 160, 44) : letter == "B" ? Color.FromArgb(196, 30, 22)
                : letter == "X" ? Color.FromArgb(40, 90, 200) : Color.FromArgb(214, 160, 10);
            var r = new RectangleF(x, cy - 11, 22, 22);
            using (var ring = new SolidBrush(Color.Black))
            {
                g.FillEllipse(ring, RectangleF.Inflate(r, 1.5f, 1.5f));
            }
            using (var b = new LinearGradientBrush(r, Mix(c, Color.White, 0.35f), Mix(c, Color.Black, 0.25f), LinearGradientMode.Vertical))
            {
                g.FillEllipse(b, r);
            }
            Caps(g, letter, fGlyph, Color.White, new RectangleF(r.X, r.Y + 0.5f, r.Width, r.Height), 0);
        }

        // A bumper (LB / RB) as a light key with dark letters, 32 wide.
        void PadBumper(Graphics g, float x, float cy, string text)
        {
            var r = new RectangleF(x, cy - 10, 32, 20);
            using (var b = new LinearGradientBrush(r, Color.FromArgb(242, 242, 242), Color.FromArgb(185, 185, 185), LinearGradientMode.Vertical))
            using (GraphicsPath p = RoundPath(r, 6))
            {
                g.FillPath(b, p);
            }
            Caps(g, text, fGlyph, Color.FromArgb(34, 34, 34), r, 0.4f);
        }

        // The hints' line at the bottom right, ending at `right`: gamepad buttons and what they do. Returns its left.
        float PadHints(Graphics g, float right, float cy, string[][] keys, string[] labels, Action[] acts)
        {
            const float gap = 4, labelGap = 8, groupGap = 22;
            var widths = new float[keys.Length];
            float total = 0;
            for (int i = 0; i < keys.Length; i++)
            {
                float w = 0;
                foreach (string k in keys[i])
                {
                    w += (k.Length == 1 ? 22 : 32) + gap;
                }
                w += labelGap - gap + (labels[i].Length > 0 ? CapsWidth(g, labels[i], fHintCaps, 1.2f) : -labelGap);
                widths[i] = w;
                total += w + (i > 0 ? groupGap : 0);
            }
            float x = right - total;
            float left = x;
            for (int i = 0; i < keys.Length; i++)
            {
                float x0 = x;
                foreach (string k in keys[i])
                {
                    if (k.Length == 1)
                    {
                        PadGlyph(g, x, cy, k);
                        x += 22 + gap;
                    }
                    else
                    {
                        PadBumper(g, x, cy, k);
                        x += 32 + gap;
                    }
                }
                x += labelGap - gap;
                if (labels[i].Length > 0)
                {
                    Caps(g, labels[i], fHintCaps, Paper, new RectangleF(x, cy - 10, 400, 20), 1.2f, StringAlignment.Near);
                }
                if (acts != null && acts[i] != null)
                {
                    AddHot(new RectangleF(x0 - 2, cy - 14, widths[i] + 4, 28), "hint" + i, acts[i]);
                }
                x = x0 + widths[i] + groupGap;
            }
            return left;
        }

        // A text button in capitals (the mouse's way where the gamepad has hints): brighter under the mouse.
        // Ends at `right`; returns its left.
        float TextButton(Graphics g, string text, float right, float cy, string id, Action click, string key = null)
        {
            float tw = CapsWidth(g, text, fHintCaps, 1.4f);
            float kw = key != null ? KeyCapWidth(g, key) + 8 : 0;
            var r = new RectangleF(right - tw - kw, cy - 13, tw + kw, 26);
            bool hv = IsHover(id);
            Caps(g, text, fHintCaps, hv ? Color.White : Color.FromArgb(200, Paper), new RectangleF(r.X, r.Y, tw, r.Height), 1.4f, StringAlignment.Near);
            if (key != null)
            {
                DrawKeyCap(g, r.X + tw + 8, cy, key);
            }
            AddHot(RectangleF.Inflate(r, 6, 4), id, click);
            return r.X;
        }

        // Black ink splashed into the corners (as under the game's button prompts), seeded: always the same.
        static void InkSplatter(Graphics g, float w, float h, int seed)
        {
            var rnd = new Random(seed);
            var old = g.SmoothingMode;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            Action<float, float, float, int> blob = (x, y, r, a) =>
            {
                var pts = new PointF[14];
                for (int i = 0; i < pts.Length; i++)
                {
                    double t = i * Math.PI * 2 / pts.Length;
                    float rr = r * (0.7f + (float)rnd.NextDouble() * 0.5f);
                    pts[i] = new PointF(x + (float)Math.Cos(t) * rr, y + (float)Math.Sin(t) * rr);
                }
                using (var b = new SolidBrush(Color.FromArgb(a, 0, 0, 0)))
                {
                    g.FillClosedCurve(b, pts);
                }
            };
            var spots = new[] { new PointF(0, h), new PointF(w, h), new PointF(0, 0), new PointF(w, 0) };
            float[] sizes = { 0.24f, 0.17f, 0.12f, 0.08f };
            for (int s = 0; s < spots.Length; s++)
            {
                float sz = sizes[s] * w;
                for (int i = 0; i < 22; i++)
                {
                    double a = rnd.NextDouble() * Math.PI * 2;
                    float d = (float)rnd.NextDouble() * sz * 0.5f;
                    blob(spots[s].X + (float)Math.Cos(a) * d, spots[s].Y + (float)Math.Sin(a) * d * 0.7f, sz * (0.08f + (float)rnd.NextDouble() * 0.14f), 130 + rnd.Next(110));
                }
                for (int i = 0; i < 55; i++)
                {
                    double a = rnd.NextDouble() * Math.PI * 2;
                    float d = sz * (0.35f + (float)rnd.NextDouble() * 0.7f);
                    blob(spots[s].X + (float)Math.Cos(a) * d, spots[s].Y + (float)Math.Sin(a) * d * 0.7f, 1 + (float)rnd.NextDouble() * w * 0.003f, 120 + rnd.Next(130));
                }
            }
            g.SmoothingMode = old;
        }

        // "RECOMPILATION" under the logo in the art: a heavy wide grotesque as the logo's letters, their warm white
        // worn with grey speckle and a few chips, a dark shadow under it. Drawn once into the main backdrop.
        void DrawRecompilation(Graphics bg, Bitmap backdrop)
        {
            // Where the logo is in the art (res\bg.jpg, 1703 x 896): the middle of "TWO" at x 875, under the
            // "40 DAY" label at y 548. DrawCover crops the sides to the window's shape.
            if (bgMainSrc == null)
            {
                return;
            }
            float sa = (float)bgMainSrc.Width / bgMainSrc.Height, da = (float)backdrop.Width / backdrop.Height;
            float k, ox, oy;
            if (sa > da)
            {
                k = (float)backdrop.Height / bgMainSrc.Height;
                ox = -(bgMainSrc.Width * k - backdrop.Width) / 2;
                oy = 0;
            }
            else
            {
                k = (float)backdrop.Width / bgMainSrc.Width;
                ox = 0;
                oy = -(bgMainSrc.Height * k - backdrop.Height) / 2;
            }
            float sx = bgMainSrc.Width / 1703f, sy = bgMainSrc.Height / 896f;
            float cx = ox + 862 * sx * k, top = oy + 548 * sy * k;
            float size = 27 * sy * k; // pixels of the backdrop
            using (FontFamily fam = Family("Arial Black", "Segoe UI Black", "Arial"))
            using (var font = new Font(fam, size, FontStyle.Regular, GraphicsUnit.Pixel))
            using (var path = new GraphicsPath())
            {
                const string text = "RECOMPILATION";
                float spacing = size * 0.26f, x = 0;
                var fmt = new StringFormat(StringFormat.GenericTypographic) { FormatFlags = StringFormatFlags.MeasureTrailingSpaces };
                foreach (char ch in text)
                {
                    string s = ch.ToString();
                    path.AddString(s, fam, (int)FontStyle.Regular, size, new PointF(x, 0), StringFormat.GenericTypographic);
                    x += bg.MeasureString(s, font, PointF.Empty, fmt).Width + spacing;
                }
                RectangleF b = path.GetBounds();
                var m = new Matrix();
                m.Translate(cx - (b.X + b.Width / 2), top - b.Y);
                path.Transform(m);
                b = path.GetBounds();

                var oldMode = bg.SmoothingMode;
                bg.SmoothingMode = SmoothingMode.AntiAlias;
                // The shadow: the path offset a few times, dark.
                foreach (var o in new[] { new PointF(0, 2.5f * k * 2), new PointF(1.5f, 1.5f), new PointF(-1, 2), new PointF(0, 4) })
                {
                    using (var sh = (GraphicsPath)path.Clone())
                    using (var mm = new Matrix())
                    using (var sb = new SolidBrush(Color.FromArgb(90, 0, 0, 0)))
                    {
                        mm.Translate(o.X, o.Y);
                        sh.Transform(mm);
                        bg.FillPath(sb, sh);
                    }
                }
                // The letters on their own layer: worn white, then chips cut out.
                using (var layer = new Bitmap(backdrop.Width, backdrop.Height, PixelFormat.Format32bppArgb))
                {
                    using (Graphics lg = Graphics.FromImage(layer))
                    {
                        lg.SmoothingMode = SmoothingMode.AntiAlias;
                        using (var white = new SolidBrush(Color.FromArgb(239, 237, 233)))
                        {
                            lg.FillPath(white, path);
                        }
                        var rnd = new Random(1703);
                        lg.SetClip(path);
                        // Grey speckle.
                        for (int i = 0; i < (int)(b.Width * b.Height / 9); i++)
                        {
                            float px = b.X + (float)rnd.NextDouble() * b.Width, py = b.Y + (float)rnd.NextDouble() * b.Height;
                            float rr = 0.5f + (float)rnd.NextDouble() * 1.2f;
                            using (var sp = new SolidBrush(Color.FromArgb(40 + rnd.Next(90), 110, 104, 98)))
                            {
                                lg.FillEllipse(sp, px - rr, py - rr, rr * 2, rr * 2);
                            }
                        }
                        // Chips: holes through the letters.
                        lg.CompositingMode = CompositingMode.SourceCopy;
                        using (var hole = new SolidBrush(Color.Transparent))
                        {
                            for (int i = 0; i < (int)(b.Width / 5); i++)
                            {
                                float px = b.X + (float)rnd.NextDouble() * b.Width, py = b.Y + (float)rnd.NextDouble() * b.Height;
                                float rw = 0.6f + (float)rnd.NextDouble() * 1.6f, rh = 0.6f + (float)rnd.NextDouble() * 1.2f;
                                lg.FillEllipse(hole, px - rw, py - rh, rw * 2, rh * 2);
                            }
                        }
                    }
                    bg.DrawImageUnscaled(layer, 0, 0);
                }
                bg.SmoothingMode = oldMode;
            }
        }
    }
}
