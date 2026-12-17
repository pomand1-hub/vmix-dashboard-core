// SPDX-License-Identifier: GPL-2.0-or-later
using System;
using System.IO;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;

class ConvertDeck {
    // Use an untitled copy. Never quit a PowerPoint instance owned by the user.
    static int PowerPoint(Type type, string input, string pdf) {
        dynamic app = Activator.CreateInstance(type);
        dynamic slides = null;
        using (var gate = new Mutex(false, @"Local\OBS_PptStageOpen")) {
            try {
                try { if (!gate.WaitOne(90000)) return 12; } catch (AbandonedMutexException) {}
                try {
                    int old = (int)app.AutomationSecurity;
                    try {
                        app.AutomationSecurity = 3; // msoAutomationSecurityForceDisable
                        slides = app.Presentations.Open(input, -1, -1, 0);
                    } finally { app.AutomationSecurity = old; }
                } finally { gate.ReleaseMutex(); }
                // ppSaveAsPDF. The untitled, hidden copy is closed without saving back.
                slides.SaveAs(pdf, 32, 0);
                return File.Exists(pdf) ? 0 : 12;
            } finally {
                if (slides != null) {
                    try { slides.Saved = -1; slides.Close(); } finally { Marshal.FinalReleaseComObject(slides); }
                }
                Marshal.FinalReleaseComObject(app);
            }
        }
    }
    static int LibreOffice(string input, string pdf) {
        string exe = null;
        foreach (var folder in new[]{Environment.SpecialFolder.ProgramFiles, Environment.SpecialFolder.ProgramFilesX86}) {
            string candidate = Path.Combine(Environment.GetFolderPath(folder), @"LibreOffice\program\soffice.com");
            if (File.Exists(candidate)) { exe = candidate; break; }
        }
        if (exe == null) return 11;
        var dir = Path.GetDirectoryName(pdf);
        var profile = new Uri(Path.Combine(dir, "profile")).AbsoluteUri;
        var args = "\"-env:UserInstallation=" + profile + "\" --headless --norestore --convert-to pdf:impress_pdf_Export --outdir \"" + dir + "\" \"" + input + "\"";
        var psi = new ProcessStartInfo(exe, args) { UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = dir };
        using (var p = Process.Start(psi)) {
            p.WaitForExit();
            if (p.ExitCode != 0) return 13;
        }
        string file = Path.Combine(dir,Path.GetFileNameWithoutExtension(input)+".pdf");
        if (!File.Exists(file)) return 13;
        if (!file.Equals(pdf, StringComparison.OrdinalIgnoreCase)) File.Move(file, pdf);
        return 0;
    }
    [STAThread]
    static int Main(string[] args) {
        if (args.Length != 3 || !File.Exists(args[0])) return 10;
        string ext = Path.GetExtension(args[0]).ToLowerInvariant();
        if (ext != ".ppt" && ext != ".pptx") return 10;
        try {
            var type = Type.GetTypeFromProgID("PowerPoint.Application");
            if (args[2] == "2" || (type == null && args[2] == "0")) return LibreOffice(args[0],args[1]);
            if (type == null) return 11;
            return PowerPoint(type,args[0],args[1]);
        } catch (Exception e) {
            Console.Error.WriteLine("PPT conversion failed: 0x{0:X8}", e.HResult);
            return 14;
        }
    }
}
