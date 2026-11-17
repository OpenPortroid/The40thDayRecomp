using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
            var widths = new float[keys.Length];
            float total = 0;
            for (int i = 0; i < keys.Length; i++)
            {
                float w = 0;
                foreach (string k in keys[i])
                {
            for (int i = 0; i < keys.Length; i++)
            {
                float x0 = x;
                foreach (string k in keys[i])
                {
                {
                    AddHot(new RectangleF(x0 - 2, cy - 14, widths[i] + 4, 28), "hint" + i, acts[i]);
                }
                x = x0 + widths[i] + groupGap;
            }
            var old = g.SmoothingMode;
            g.SmoothingMode = SmoothingMode.AntiAlias;
