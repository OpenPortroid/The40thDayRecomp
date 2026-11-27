using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Runtime.InteropServices;

namespace AO40Launcher
{
    sealed partial class LauncherForm
    {
        struct Motion
        {
            public float From, To;
            public long Started;
        }

        struct Reveal
        {
            public object Content;
            public long Started;
        }

        readonly Stopwatch motionClock = Stopwatch.StartNew();
        readonly Dictionary<string, Motion> motionValues = new Dictionary<string, Motion>();
        Reveal screenMotion, settingsMotion, promptMotion, versionsMotion, confirmMotion, dropMotion, toastMotion, releaseMotion;
        long frameTime;
        bool animateFrame, motionActive;
        const uint SpiGetClientAreaAnimation = 0x1042;

        [DllImport("user32.dll")]
        static extern bool SystemParametersInfo(uint action, uint param, out int value, uint flags);

        bool clientAnimations = ClientAnimationsEnabled();
        static bool ClientAnimationsEnabled()
        {
            int enabled;
            return !SystemParametersInfo(SpiGetClientAreaAnimation, 0, out enabled, 0) || enabled != 0;
        }

        void UpdateClientAnimations()
        {
            bool enabled = ClientAnimationsEnabled();
            if (enabled == clientAnimations) return;
            clientAnimations = enabled;
            motionValues.Clear();
            Invalidate();
        }

        void BeginMotionFrame()
        {
            frameTime = motionClock.ElapsedMilliseconds;
            animateFrame = clientAnimations && !snapshotting && !liveSizing;
            motionActive = false;
            if (screen != UiScreen.Settings) settingsMotion = default(Reveal);
            if (!PromptShown) promptMotion = default(Reveal);
            if (!VersionsShown)
            {
                versionsMotion = default(Reveal);
                releaseMotion = default(Reveal);
            }
            if (confirm == null) confirmMotion = default(Reveal);
            if (dropRow == null) dropMotion = default(Reveal);
            if (toast == null) toastMotion = default(Reveal);
        }

        float EaseMotion(long started, int duration)
        {
            float t = (float)(frameTime - started) / duration;
            if (t >= 1) return 1;
            motionActive = true;
            float left = 1 - t;
            return 1 - left * left * left;
        }

        float RevealProgress(ref Reveal reveal, object content, int duration = 200)
        {
            if (!animateFrame) return 1;
            if (!Equals(reveal.Content, content))
            {
                reveal.Content = content;
                reveal.Started = frameTime;
            }
            return EaseMotion(reveal.Started, duration);
        }

        float MotionValue(string id, float target, int duration = 145, bool immediate = false)
        {
            if (!animateFrame) return target;
            Motion motion;
            if (!motionValues.TryGetValue(id, out motion) || immediate)
            {
                motionValues[id] = new Motion { From = target, To = target, Started = frameTime };
                return target;
            }
            if (motion.To != target)
            {
                float previous = motion.From == motion.To ? motion.To : Mix(motion.From, motion.To, EaseMotion(motion.Started, duration));
                motion = new Motion { From = previous, To = target, Started = frameTime };
                motionValues[id] = motion;
            }
            return motion.From == motion.To ? target : Mix(motion.From, motion.To, EaseMotion(motion.Started, duration));
        }

        static float Mix(float from, float to, float amount)
        {
            return from + (to - from) * amount;
        }

        static Color Blend(Color from, Color to, float amount)
        {
            return Color.FromArgb((int)Math.Round(Mix(from.A, to.A, amount)), (int)Math.Round(Mix(from.R, to.R, amount)),
                (int)Math.Round(Mix(from.G, to.G, amount)), (int)Math.Round(Mix(from.B, to.B, amount)));
        }

        void DrawMotionShade(Graphics g, RectangleF area, int alpha, float progress)
        {
            int opacity = (int)(alpha * progress);
            if (opacity > 0) Fill(g, Color.FromArgb(opacity, InkDeep), area);
        }
    }
}
