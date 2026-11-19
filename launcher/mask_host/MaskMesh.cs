using System;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;

namespace AO40MaskCreator
{
    static class MaskMesh
    {
        const uint PackageTag = 0x9E2A83C1;
        const int BlockSize = 0x20000;
        const int FrameSize = 0x8000;
        // The cooked uu_mask.Meshes.uu_mask export in the retail campaign's Startup_int.xxx.
        const int VertexArray = 0x7004CF;
        const int VertexStride = 40;
        const int VertexCount = 557;
        const int IndexCount = 2772;

        public static object Read(string assets)
        {
            try
            {
                string package = Path.Combine(assets, "AO3Game", "CookedXenon", "Startup_int.xxx");
                using (var input = new BinaryReader(File.OpenRead(package)))
                {
                    byte[] block = ReadBlock(input, VertexArray / BlockSize);
                    return DecodeMesh(block);
                }
            }
            catch (IOException) { return null; }
            catch (InvalidDataException) { return null; }
            catch (UnauthorizedAccessException) { return null; }
            catch (Win32Exception) { return null; }
        }

        static byte[] ReadBlock(BinaryReader input, int target)
        {
            if (ReadBig32(input) != PackageTag || ReadBig32(input) != BlockSize) throw new InvalidDataException();
            ReadBig32(input); // Compressed byte count across all blocks.
            uint total = ReadBig32(input);
            if (total <= VertexArray || total > 128 * 1024 * 1024) throw new InvalidDataException();
            long offset = 16 + ((total + BlockSize - 1) / BlockSize) * 8;
            for (int i = 0; i < target; i++)
            {
                offset += ReadBig32(input);
                ReadBig32(input);
            }
            uint storedSize = ReadBig32(input);
            uint decodedSize = ReadBig32(input);
            if (decodedSize != BlockSize || storedSize > BlockSize * 2 || offset + storedSize > input.BaseStream.Length)
                throw new InvalidDataException();
            input.BaseStream.Position = offset;
            return ExpandBlock(input.ReadBytes((int)storedSize));
        }

        static byte[] ExpandBlock(byte[] block)
        {
            // Xbox XMem and CAB both use LZX here. Reframe one block as a cabinet
            // with a 128 KiB window and use the Windows LZX decoder.
            byte[] frames;
            using (var source = new BinaryReader(new MemoryStream(block)))
            using (var output = new MemoryStream())
            using (var writer = new BinaryWriter(output))
            {
                for (int i = 0; i < BlockSize / FrameSize; i++)
                {
                    int next = source.ReadByte();
                    int decoded = next == 0xFF ? ReadBig16(source) : FrameSize;
                    int stored = next == 0xFF ? ReadBig16(source) : (next << 8) | source.ReadByte();
                    var bytes = source.ReadBytes(stored);
                    if (decoded != FrameSize || stored == 0 || bytes.Length != stored) throw new InvalidDataException();
                    writer.Write(0u); // CFDATA checksum is optional.
                    writer.Write((ushort)stored);
                    writer.Write((ushort)decoded);
                    writer.Write(bytes);
                }
                frames = output.ToArray();
            }

            string scratch = Path.Combine(Path.GetTempPath(), "ao40-mask-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(scratch);
            string cabinet = Path.Combine(scratch, "mesh.cab");
            string expanded = Path.Combine(scratch, "mesh.bin");
            try
            {
                using (var writer = new BinaryWriter(File.Create(cabinet)))
                {
                    const int filesOffset = 44; // CFHEADER and one CFFOLDER.
                    const int dataOffset = filesOffset + 16 + 9; // CFFILE and "mesh.bin\0".
                    writer.Write(0x4643534Du); // MSCF
                    writer.Write(0u);
                    writer.Write(dataOffset + frames.Length);
                    writer.Write(0u);
                    writer.Write(filesOffset);
                    writer.Write(0u);
                    writer.Write((byte)3); // minor version
                    writer.Write((byte)1); // major version
                    writer.Write((ushort)1); // folder count
                    writer.Write((ushort)1); // file count
                    writer.Write(new byte[6]); // flags, set ID, cabinet number
                    writer.Write(dataOffset);
                    writer.Write((ushort)(BlockSize / FrameSize));
                    writer.Write((ushort)0x1103); // LZX, window bits 17
                    writer.Write(BlockSize);
                    writer.Write(new byte[12]); // folder offset, folder index, date/time, attributes
                    writer.Write(System.Text.Encoding.ASCII.GetBytes("mesh.bin\0"));
                    writer.Write(frames);
                }
                var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "expand.exe"),
                    "\"" + cabinet + "\" \"" + expanded + "\"") { UseShellExecute = false, CreateNoWindow = true };
                using (var process = Process.Start(start))
                {
                    if (!process.WaitForExit(10000))
                    {
                        process.Kill();
                        process.WaitForExit();
                        throw new InvalidDataException();
                    }
                    if (process.ExitCode != 0 || new FileInfo(expanded).Length != BlockSize) throw new InvalidDataException();
                }
                return File.ReadAllBytes(expanded);
            }
            finally
            {
                File.Delete(expanded);
                File.Delete(cabinet);
                Directory.Delete(scratch);
            }
        }

        static object DecodeMesh(byte[] block)
        {
            var positions = new float[VertexCount * 3];
            var uv = new float[VertexCount * 2];
            var indices = new int[IndexCount];
            using (var input = new BinaryReader(new MemoryStream(block)))
            {
                input.BaseStream.Position = VertexArray % BlockSize;
                if (ReadBig32(input) != VertexStride || ReadBig32(input) != VertexCount) throw new InvalidDataException();
                for (int i = 0; i < VertexCount; i++)
                {
                    float x = ReadBigFloat(input), y = ReadBigFloat(input), z = ReadBigFloat(input);
                    // The static mesh's local axes are X across, Y forward and Z up.
                    positions[i * 3] = x;
                    positions[i * 3 + 1] = z;
                    positions[i * 3 + 2] = y;
                    input.BaseStream.Position += 20; // padding, normal, tangent, color
                    uv[i * 2] = ReadBigFloat(input);
                    uv[i * 2 + 1] = ReadBigFloat(input);
                }
                if (ReadBig32(input) != VertexCount || ReadBig32(input) != 0 || ReadBig32(input) != 2 ||
                    ReadBig32(input) != IndexCount) throw new InvalidDataException();
                for (int i = 0; i < IndexCount; i++)
                {
                    indices[i] = ReadBig16(input);
                    if (indices[i] >= VertexCount) throw new InvalidDataException();
                }
                if (indices[0] != 63 || indices[1] != 64 || indices[2] != 61) throw new InvalidDataException();
            }
            Normalize(positions);
            FaceOutward(positions, indices);
            return new { pos = positions, uv = uv, index = indices };
        }

        static void Normalize(float[] positions)
        {
            var min = new[] { float.MaxValue, float.MaxValue, float.MaxValue };
            var max = new[] { float.MinValue, float.MinValue, float.MinValue };
            for (int i = 0; i < positions.Length; i++)
            {
                int axis = i % 3;
                min[axis] = Math.Min(min[axis], positions[i]);
                max[axis] = Math.Max(max[axis], positions[i]);
            }
            float span = Math.Max(max[0] - min[0], Math.Max(max[1] - min[1], max[2] - min[2]));
            if (span <= 0 || span > 100) throw new InvalidDataException();
            for (int i = 0; i < positions.Length; i++)
            {
                int axis = i % 3;
                positions[i] = (positions[i] - (min[axis] + max[axis]) * 0.5f) * (2.2f / span);
            }
        }

        static void FaceOutward(float[] p, int[] indices)
        {
            // Same outward winding as the frame capture tool, relative to a point behind the face.
            for (int t = 0; t < indices.Length; t += 3)
            {
                int a = indices[t] * 3, b = indices[t + 1] * 3, c = indices[t + 2] * 3;
                float ux = p[b] - p[a], uy = p[b + 1] - p[a + 1], uz = p[b + 2] - p[a + 2];
                float vx = p[c] - p[a], vy = p[c + 1] - p[a + 1], vz = p[c + 2] - p[a + 2];
                float x = (p[a] + p[b] + p[c]) / 3;
                float y = (p[a + 1] + p[b + 1] + p[c + 1]) / 3;
                float z = (p[a + 2] + p[b + 2] + p[c + 2]) / 3 + 0.9f;
                if ((uy * vz - uz * vy) * x + (uz * vx - ux * vz) * y + (ux * vy - uy * vx) * z < 0)
                {
                    int swap = indices[t + 1];
                    indices[t + 1] = indices[t + 2];
                    indices[t + 2] = swap;
                }
            }
        }

        static int ReadBig16(BinaryReader input) { return (input.ReadByte() << 8) | input.ReadByte(); }
        static uint ReadBig32(BinaryReader input) { return ((uint)ReadBig16(input) << 16) | (uint)ReadBig16(input); }

        static float ReadBigFloat(BinaryReader input)
        {
            float value = BitConverter.ToSingle(BitConverter.GetBytes(ReadBig32(input)), 0);
            if (float.IsNaN(value) || float.IsInfinity(value)) throw new InvalidDataException();
            return value;
        }
    }
}
