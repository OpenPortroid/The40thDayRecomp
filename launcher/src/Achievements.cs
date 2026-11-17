using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Globalization;
using System.IO;
using System.Linq;
                {
                    if (Game.IsRunning())
                    {
                        ShowToast(L.T("Close the game first."), true);
                        return;
                    }
        void DrawStatsChips(Graphics g, float cy)
        {
            const float x = 24;
            var r = new RectangleF(left, cy - h / 2, padX + icon + gap + tw + padX, h);
            FillRound(g, IsHover(id) ? Color.FromArgb(230, InkRaise) : Color.FromArgb(178, InkDeep), r, h / 2);
            DrawText(g, text, fSmall, PaperHi, new RectangleF(r.X + padX + icon + gap, r.Y, tw + 2, h), fmt);
            FillRound(g, IsHover(id) ? Color.FromArgb(230, InkRaise) : Color.FromArgb(178, InkDeep), r, h / 2);
            {
                GraphicsState st = g.Save();
                g.SmoothingMode = SmoothingMode.AntiAlias;
        {
            GraphicsState st = g.Save();
            g.SmoothingMode = SmoothingMode.AntiAlias;
            g.TranslateTransform(cx, cy);
            g.ScaleTransform(k, k);
            using (var pen = new Pen(PaperHi, 1.8f) { StartCap = LineCap.Round, EndCap = LineCap.Round, LineJoin = LineJoin.Round })
            {
