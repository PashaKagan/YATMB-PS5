// In-process entry for the PS5 build: the same request/reply as Program.cs's --serve loop, one call per line.
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json.Nodes;

static class Ps5XlateExport
{
    [UnmanagedCallersOnly(EntryPoint = "ns2_xlate_line")]
    static unsafe int Line(byte* line, byte* reply, int cap)
    {
        string key = "?", err;
        try
        {
            var req = JsonNode.Parse(Marshal.PtrToStringUTF8((IntPtr)line)).AsObject();
            var job = req["job"].AsObject(); string o = (string)req["out"];
            key = (string)job["key"];
            Directory.CreateDirectory(o);
            err = SwshXlate.Translate(job, o);
        }
        catch (Exception e) { err = $"{e.GetType().Name}: {e.Message.Split((char)10)[0]}"; }
        byte[] b = Encoding.UTF8.GetBytes(err == null ? $"ok {key}" : $"fail {key} {err}");
        int n = Math.Min(b.Length, cap - 1);
        for (int i = 0; i < n; i++) reply[i] = b[i];
        reply[n] = 0;
        return err == null ? 0 : 1;
    }
}
