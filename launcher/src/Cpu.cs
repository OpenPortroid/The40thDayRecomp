using System.Runtime.InteropServices;

namespace AO40Launcher
{
    // What the CPU can run: the main build is compiled for x86-64-v3 (AVX2, port\CMakeLists.txt AO2_CPU_ARCH).
    static class Cpu
    {
        [DllImport("kernel32.dll")]
        static extern bool IsProcessorFeaturePresent(int feature);

        const int PF_SSE4_2_INSTRUCTIONS_AVAILABLE = 38;
        const int PF_AVX_INSTRUCTIONS_AVAILABLE = 39;
        const int PF_AVX2_INSTRUCTIONS_AVAILABLE = 40;

        // Debug: --pretend-no-avx2.
        public static bool PretendNoAvx2;
        static bool? avx2;
        static bool? avx;

        public static bool HasAvx()
        {
            if (avx == null) avx = IsProcessorFeaturePresent(PF_AVX_INSTRUCTIONS_AVAILABLE);
            return avx.Value;
        }

        // AVX2 usable (CPU and OS). Every such CPU also has the rest of x86-64-v3 (BMI2, MOVBE, FMA...).
        public static bool HasAvx2()
        {
            if (PretendNoAvx2)
            {
                return false;
            }
            if (avx2 == null)
            {
                avx2 = Detect();
            }
            return avx2.Value;
        }

        static bool Detect()
        {
            try
            {
                if (IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE))
                {
                    return true;
                }
                // PF_SSSE3..PF_AVX512F came with Windows 10 2004: an older Windows answers no to all of them. SSE4.2
                // is on every CPU the game runs on, so a yes to it means the AVX2 answer is real.
                if (IsProcessorFeaturePresent(PF_SSE4_2_INSTRUCTIONS_AVAILABLE))
                {
                    return false;
                }
            }
            catch
            {
            }
            // Windows could not confirm usable AVX2.
            return false;
        }
    }
}
