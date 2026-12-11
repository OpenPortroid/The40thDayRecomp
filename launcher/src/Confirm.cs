using System;
using System.Drawing;
using System.Windows.Forms;

namespace AO40Launcher
{
    // A question over any screen: a title, a text, an optional check box (an extra the user has to choose
    // by hand, off at first) and two buttons. The rest of the window is dimmed and not clickable.
    sealed class Confirm
    {
        public string Title;
        public string Text;
        public string ShaderTiming;
        public string Destination;
        public string Check;       // the check box's text; null: none
        public bool Checked;
        public string Ok = "OK";
        public string Secondary = "CANCEL";
        public Action OnSecondary;
        public bool DefaultOk;
        public bool Danger;        // the title in red (deleting things)
        public Action<bool> OnOk;  // gets the check box's state
    }

    sealed partial class LauncherForm
    {
        Confirm confirm;
        int confirmSel; // -1 = no selection, 0 = OK, 1 = cancel, 2 = the check box

        void Ask(Confirm c)
        {
            ActiveControl = null;
            CloseDrop();
            confirm = c;
            confirmSel = c.Destination != null ? -1 : c.DefaultOk ? 0 : 1;
            LayoutRows(false);
        }

        void CloseConfirm()
        {
            confirm = null;
            LayoutRows(false);
        }

        void ConfirmActivate(int i)
        {
            Confirm c = confirm;
            if (c == null || i < 0)
            {
                return;
            }
            if (i == 2)
            {
                c.Checked = !c.Checked;
                Invalidate();
                return;
            }
            confirm = null;
            if (i == 0 && c.OnOk != null)
            {
                c.OnOk(c.Checked);
            }
            if (i == 1 && c.OnSecondary != null)
            {
                c.OnSecondary();
            }
            LayoutRows(false);
        }

        // The order focus moves in: the check box (if any), OK, cancel.
        void ConfirmMove(int dir)
        {
            int[] order = confirm.Check != null ? new[] { 2, 0, 1 } : new[] { 0, 1 };
            int i = Array.IndexOf(order, confirmSel);
            if (i < 0)
            {
                confirmSel = dir > 0 ? order[0] : order[order.Length - 1];
            }
            else
            {
                confirmSel = order[(i + dir + order.Length) % order.Length];
            }
            Invalidate();
        }

        bool ConfirmKey(Keys key)
        {
            switch (key)
            {
                case Keys.Left:
                case Keys.Up:
                case Keys.Shift | Keys.Tab:
                    ConfirmMove(-1);
                    break;
                case Keys.Right:
                case Keys.Down:
                case Keys.Tab:
                    ConfirmMove(1);
                    break;
                case Keys.Enter:
                case Keys.Space:
                    ConfirmActivate(confirmSel);
                    break;
                case Keys.Escape:
                    CloseConfirm();
                    break;
            }
            return true;
        }

        void ConfirmPad(int b)
        {
            switch (b)
            {
                case Gamepad.DpadLeft:
                case Gamepad.DpadUp:
                    ConfirmMove(-1);
                    break;
                case Gamepad.DpadRight:
                case Gamepad.DpadDown:
                    ConfirmMove(1);
                    break;
                case Gamepad.A:
                    ConfirmActivate(confirmSel);
                    break;
                case Gamepad.B:
                    CloseConfirm();
                    break;
            }
        }

        void DrawConfirm(Graphics g)
        {
            Confirm c = confirm;
            float reveal = RevealProgress(ref confirmMotion, c);
            float offset = 11 * (1 - reveal);
            DrawMotionShade(g, new RectangleF(0, 0, W, H), 190, 0.45f + 0.55f * reveal);
            if (c.Destination != null)
            {
                DrawLinkConfirm(g, c, offset);
                return;
            }
            if (c.ShaderTiming != null)
            {
                DrawShaderConfirm(g, c, offset);
                return;
            }

            bool check = c.Check != null;
            var box = new RectangleF((W - 560) / 2, (check ? 170 : 186) + offset, 560, check ? 276 : 236);
            Panel(g, box, true);
            Caps(g, L.T(c.Title), fTitle, c.Danger ? Crimson : PaperHi, new RectangleF(box.X, box.Y + 22, box.Width, 22), 2.4f);
            var text = new StringFormat { Alignment = StringAlignment.Center };
            DrawText(g, c.Text, fLabel, TextLight, new RectangleF(box.X + 30, box.Y + 60, box.Width - 60, 96), text);

            if (check)
            {
                var row = new RectangleF(box.X + 40, box.Bottom - 116, box.Width - 80, 32);
                bool lit = confirmSel == 2 || IsHover("cf_check");
                if (lit)
                {
                    SelectionBar(g, row);
                }
                var cb = new RectangleF(row.X + 14, row.Y + 8, 16, 16);
                Outline(g, lit ? PaperHi : Color.FromArgb(150, Paper), cb);
                if (c.Checked)
                {
                    Fill(g, Crimson, new RectangleF(cb.X + 4, cb.Y + 4, 8, 8));
                }
                var fmt = new StringFormat { LineAlignment = StringAlignment.Center, Trimming = StringTrimming.EllipsisCharacter, FormatFlags = StringFormatFlags.NoWrap };
                DrawText(g, L.T(c.Check), fLabel, c.Checked ? Crimson : lit ? PaperHi : TextLight,
                    new RectangleF(cb.Right + 12, row.Y, row.Right - cb.Right - 16, row.Height), fmt);
                AddHot(row, "cf_check", () => ConfirmActivate(2));
            }

            var ok = new RectangleF(box.X + box.Width / 2 - 10 - 190, box.Bottom - 66, 190, 42);
            var cancel = new RectangleF(box.X + box.Width / 2 + 10, box.Bottom - 66, 190, 42);
            DrawConfirmButtons(g, c, ok, cancel, true);
        }

        void DrawShaderConfirm(Graphics g, Confirm c, float offset)
        {
            const float width = 498, height = 237, inset = 27, gap = 12;
            var box = new RectangleF((W - width) / 2, (H - height) / 2 + offset, width, height);
            Panel(g, box, true);

            float left = box.X + inset, right = box.Right - inset;
            using (var middle = new StringFormat { LineAlignment = StringAlignment.Center })
            {
                DrawText(g, L.T(c.Title), fHero, PaperHi, new RectangleF(left, box.Y + 24, right - left, 42), middle);
                DrawText(g, c.ShaderTiming, fSmall, Ember,
                    new RectangleF(left + 23, box.Y + 126, right - left - 23, 24), middle);
            }
            using (var body = new StringFormat())
            {
                DrawText(g, c.Text, fReading, TextLight, new RectangleF(left, box.Y + 77, right - left, 46), body);
            }
            float clockY = box.Y + 138;
            using (var pen = new Pen(Ember, 1.15f))
            {
                g.DrawEllipse(pen, left + 2, clockY - 6, 12, 12);
                g.DrawLines(pen, new[] { new PointF(left + 8, clockY - 3), new PointF(left + 8, clockY),
                                        new PointF(left + 11, clockY + 1) });
            }
            Line(g, Hairline, left, box.Y + 166, right, box.Y + 166);

            float buttonWidth = (right - left - gap) / 2;
            var ok = new RectangleF(left, box.Bottom - 54, buttonWidth, 36);
            var cancel = new RectangleF(ok.Right + gap, ok.Y, buttonWidth, ok.Height);
            DrawConfirmButtons(g, c, ok, cancel, true);
        }

        void DrawLinkConfirm(Graphics g, Confirm c, float offset)
        {
            const float width = 448, height = 198, inset = 26;
            var box = new RectangleF((W - width) / 2, (H - height) / 2 + offset, width, height);
            Panel(g, box, true);

            float left = box.X + inset;
            float contentWidth = width - 2 * inset;
            Stamp(g, L.T(c.Title), fTag, left, box.Y + 21, -3f, 12, 6, 1.5f);
            using (var text = new StringFormat { LineAlignment = StringAlignment.Center })
            {
                DrawText(g, c.Text, fLabel, TextLight, new RectangleF(left, box.Y + 57, contentWidth, 26), text);
                var address = new RectangleF(left, box.Y + 88, contentWidth, 32);
                Fill(g, Color.FromArgb(56, 0, 0, 0), address);
                Outline(g, Hairline, address);
                DrawText(g, c.Destination, fTitleSub, PaperHi,
                    new RectangleF(address.X + 12, address.Y, address.Width - 24, address.Height), text);
            }

            const float buttonWidth = 132, buttonHeight = 36, gap = 12;
            var cancel = new RectangleF(box.Right - inset - buttonWidth, box.Bottom - 56, buttonWidth, buttonHeight);
            var ok = new RectangleF(cancel.X - gap - buttonWidth, cancel.Y, buttonWidth, buttonHeight);
            DrawConfirmButtons(g, c, ok, cancel, false);
        }

        void DrawConfirmButtons(Graphics g, Confirm c, RectangleF ok, RectangleF cancel, bool primaryOk)
        {
            bool onButton = IsHover("cf_ok") || IsHover("cf_cancel");
            FlatButton(g, ok, "cf_ok", L.T(c.Ok), fBtn, primaryOk, IsHover("cf_ok") || (!onButton && confirmSel == 0), false);
            FlatButton(g, cancel, "cf_cancel", L.T(c.Secondary), fBtn, false, IsHover("cf_cancel") || (!onButton && confirmSel == 1), false);
            AddHot(ok, "cf_ok", () => ConfirmActivate(0));
            AddHot(cancel, "cf_cancel", () => ConfirmActivate(1));
        }
    }
}
