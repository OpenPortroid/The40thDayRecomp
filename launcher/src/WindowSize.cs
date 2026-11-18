using System;
using System.Drawing;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AO40Launcher
{
    // The window can be resized by its edges and corners (it has no frame: the edges answer the hit test as a
    // frame would). The canvas keeps its shape, so the size follows the drag with the canvas' aspect and
    // everything scales with it. While the edge is dragged the backdrops are stretched; on release they are built
    // again at the new size. The width is kept in launcher_width.
    sealed partial class LauncherForm
    {
        const int WM_NCHITTEST = 0x84, WM_SIZING = 0x214, WM_ENTERSIZEMOVE = 0x231, WM_EXITSIZEMOVE = 0x232;
        const int HTCLIENT = 1, HTLEFT = 10, HTRIGHT = 11, HTTOP = 12, HTTOPLEFT = 13, HTTOPRIGHT = 14,
            HTBOTTOM = 15, HTBOTTOMLEFT = 16, HTBOTTOMRIGHT = 17;
        const int WMSZ_LEFT = 1, WMSZ_RIGHT = 2, WMSZ_TOP = 3, WMSZ_TOPLEFT = 4, WMSZ_TOPRIGHT = 5, WMSZ_BOTTOM = 6,
            WMSZ_BOTTOMLEFT = 7, WMSZ_BOTTOMRIGHT = 8;

        bool liveSizing; // an edge is being dragged

        [StructLayout(LayoutKind.Sequential)]
        struct RECT
        {
            public int Left, Top, Right, Bottom;
        }

        // The smallest and the largest width: down to a little over half of 1200, up to the monitor's work area.
        int MinClientWidth
        {
            get { return (int)Math.Round(W * 0.55f); }
        }

        int MaxClientWidth
        {
            get
            {
                Rectangle wa = Screen.FromHandle(Handle).WorkingArea;
                return Math.Max(MinClientWidth, (int)Math.Min(wa.Width, wa.Height * W / H));
            }
        }

        // The size the launcher opens at: the saved width, else the DPI's (scale as computed), within the screen.
        float StartScale(float dpiScale, Rectangle wa)
        {
            float fit = Math.Min(wa.Width / W, wa.Height / H);
            float s = Math.Min(dpiScale, fit * 0.96f);
            int saved = S.Int("launcher_width");
            if (saved > 0)
            {
                s = Math.Max(MinClientWidth / W, Math.Min(fit, saved / W));
            }
            return s;
        }

        // Messages for the resizing; true when handled.
        bool WindowProcResize(ref Message m)
        {
            switch (m.Msg)
            {
                case WM_NCHITTEST:
                {
                    base.WndProc(ref m);
                    if ((int)m.Result != HTCLIENT || WindowState != FormWindowState.Normal || snapshotting)
                    {
                        return true;
                    }
                    long lp = m.LParam.ToInt64();
                    Point p = PointToClient(new Point((short)(lp & 0xFFFF), (short)((lp >> 16) & 0xFFFF)));
                    int grip = Math.Max(6, (int)Math.Round(7 * scale)), corner = grip * 2;
                    bool l = p.X < grip, r = p.X >= ClientSize.Width - grip, t = p.Y < grip, b = p.Y >= ClientSize.Height - grip;
                    bool lc = p.X < corner, rc = p.X >= ClientSize.Width - corner, tc = p.Y < corner, bc = p.Y >= ClientSize.Height - corner;
                    int ht = (t && lc) || (l && tc) ? HTTOPLEFT : (t && rc) || (r && tc) ? HTTOPRIGHT
                        : (b && lc) || (l && bc) ? HTBOTTOMLEFT : (b && rc) || (r && bc) ? HTBOTTOMRIGHT
                        : l ? HTLEFT : r ? HTRIGHT : t ? HTTOP : b ? HTBOTTOM : HTCLIENT;
                    m.Result = (IntPtr)ht;
                    return true;
                }
                case WM_SIZING:
                {
                    // The canvas' shape: the dragged side sets the size, the other follows.
                    var rc = (RECT)Marshal.PtrToStructure(m.LParam, typeof(RECT));
                    int edge = m.WParam.ToInt32();
                    int w = rc.Right - rc.Left, h = rc.Bottom - rc.Top;
                    if (edge == WMSZ_TOP || edge == WMSZ_BOTTOM)
                    {
                        w = (int)Math.Round(h * W / H);
                    }
                    w = Math.Max(MinClientWidth, Math.Min(MaxClientWidth, w));
                    h = (int)Math.Round(w * H / W);
                    bool fromLeft = edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT;
                    bool fromTop = edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT;
                    if (fromLeft)
                    {
                        rc.Left = rc.Right - w;
                    }
                    else
                    {
                        rc.Right = rc.Left + w;
                    }
                    if (fromTop)
                    {
                        rc.Top = rc.Bottom - h;
                    }
                    else
                    {
                        rc.Bottom = rc.Top + h;
                    }
                    Marshal.StructureToPtr(rc, m.LParam, false);
                    m.Result = (IntPtr)1;
                    return true;
                }
                case WM_ENTERSIZEMOVE:
                    liveSizing = true;
                    return false;
                case WM_EXITSIZEMOVE:
                    liveSizing = false;
                    if (bgMain != null && bgMain.Size != ClientSize || bgDim != null && bgDim.Size != ClientSize)
                    {
                        DropBackdrops();
                        S["launcher_width"] = ClientSize.Width.ToString(CultureInfo.InvariantCulture);
                        S.Save();
                    }
                    Invalidate();
                    return false;
            }
            return false;
        }

        void DropBackdrops()
        {
            if (bgMain != null)
            {
                bgMain.Dispose();
                bgMain = null;
            }
            if (bgDim != null)
            {
                bgDim.Dispose();
                bgDim = null;
            }
        }

        // The canvas' scale follows the window's width; the real text boxes follow it.
        void ApplyScale()
        {
            if (ClientSize.Width <= 0)
            {
                return;
            }
            float s = ClientSize.Width / W;
            if (Math.Abs(s - scale) < 0.0001f)
            {
                return;
            }
            scale = s;
            ClearStrokes();
            if (tabs == null)
            {
                return;
            }
            foreach (Row r in AllRows())
            {
                if (r.Box != null)
                {
                    Font old = r.Box.Font;
                    r.Box.Font = new Font(famCond, 17f * scale, FontStyle.Regular, GraphicsUnit.Pixel);
                    old.Dispose();
                }
            }
            LayoutRows(false);
        }
    }
}
