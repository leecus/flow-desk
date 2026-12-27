using System.Diagnostics;
using System.Windows.Media.Imaging;
using System.Windows.Threading;
namespace FlowDesk;

static class Verify
{
    static void Check(bool ok, string what) { if (!ok) throw new Exception(what); }
    static async Task Ready(Pane p, int count)
    {
        for (int i = 0; i < 200; i++) { if (p.grid.ItemsSource != null && p.grid.Items.Count == count) return; await Task.Delay(50); }
        throw new Exception($"Timeout: {p.Location} {p.grid.Items.Count}/{count}");
    }
    public static async Task Run(MainWindow w)
    {
        int code = 1; using var log = new StreamWriter("verify.log") { AutoFlush = true }; Console.SetOut(log);
        var path = Directory.CreateTempSubdirectory("FlowDeskTest").FullName;
        try
        {
            var p = w.panes[0];
            Check(w.panes.All(pane => pane.Location == @"C:\"), "default directory");
            if (Environment.GetCommandLineArgs().Contains("--video-only"))
            {
                await Videos(true); code = 0; Console.WriteLine("PASS"); return;
            }
            string dest = Directory.CreateDirectory(Path.Combine(path, "Target")).FullName;
            var file = Path.Combine(path, "sample.txt"); File.WriteAllText(file, "flow");
            p.Go(path); await Ready(p, 2);
            await Shell.Run(IntPtr.Zero, 2, [file], dest);
            string copy = Path.Combine(dest, "sample.txt"); Check(File.ReadAllText(copy) == "flow", "copy");
            string other = Directory.CreateDirectory(Path.Combine(path, "Moved")).FullName;
            await Shell.Run(IntPtr.Zero, 1, [copy], other);
            Check(!File.Exists(copy) && File.Exists(Path.Combine(other, "sample.txt")), "move");
            p.NewTab(dest); await Ready(p, 0); p.CloseTab(1); await Ready(p, 3);
            p.Go(other); await Ready(p, 1); p.Travel(false); await Ready(p, 3);
            var sw = Stopwatch.StartNew();
            await Task.Run(() => Parallel.For(0, 10000, new ParallelOptions { MaxDegreeOfParallelism = 4 }, i => File.WriteAllText(Path.Combine(other, $"Project {i:D5}.txt"), "test")));
            Console.WriteLine($"create {sw.ElapsedMilliseconds}ms");
            foreach (var folder in new[] { "设计素材", "会议记录", "活动照片", "季度报告", "品牌指南" }) Directory.CreateDirectory(Path.Combine(path, folder));
            w.panes[1].Go(path); await Ready(w.panes[1], 8);
            sw.Restart(); p.Go(other); await Ready(p, 10001);
            await w.Dispatcher.InvokeAsync(() => w.UpdateLayout(), DispatcherPriority.ContextIdle);
            Console.WriteLine($"open {sw.ElapsedMilliseconds}ms");
            Check(p.grid.ItemContainerGenerator.ContainerFromIndex(9000) == null, "virtualization");
            p.grid.ScrollIntoView(p.grid.Items[9000]); await Task.Delay(200);
            Check(p.grid.ItemContainerGenerator.ContainerFromIndex(9000) != null, "scroll");
            void Capture(string name)
            {
                w.UpdateLayout();
                var bmp = new RenderTargetBitmap((int)w.ActualWidth, (int)w.ActualHeight, 96, 96, PixelFormats.Pbgra32);
                bmp.Render((Visual)w.Content); var enc = new PngBitmapEncoder(); enc.Frames.Add(BitmapFrame.Create(bmp));
                using var f = File.Create(name + ".png"); enc.Save(f);
            }
            Capture("light");
            var data = Entry.Read(other, default);
            Check(Entry.View(data, "project 099", 0, false, default).Length == 100, "filter");
            Check(Entry.View(data, "project", 0, true, default).First().Name == "Project 09999.txt", "sort");
            w.settings.Theme = 2; w.ApplyTheme();
            p.Go(path); p.Go(other); await Ready(p, 10001);
            w.Layout(4); w.settings.Dark = true; w.settings.Theme = 1; w.ApplyTheme();
            w.panes[2].Go(dest); w.panes[3].Go(path); await Ready(w.panes[3], 8); await Task.Delay(300);
            Capture("dark"); w.Layout(1); Check(w.panes[1].grid.ItemsSource == null, "suspend");

            var rename = Directory.CreateDirectory(Path.Combine(path, "Rename")).FullName;
            File.WriteAllText(Path.Combine(rename, "Summer-A.txt"), "hello");
            File.WriteAllText(Path.Combine(rename, "Summer-B.txt"), "world");
            var before = Entry.Read(rename, default).OrderBy(e => e.Name).ToArray();
            Check(new RenameRule("same", "", "", 1).Plan(before).Any(x => x.Problem != ""), "duplicate");
            Check(new RenameRule("NUL", "", "", 1).Plan(before).All(x => x.Problem != ""), "reserved");
            Check(new RenameRule("../a", "", "", 1).Plan(before).All(x => x.Problem != ""), "escape");
            var steps = new RenameRule("{n}-{name}", "Summer", "旅行", 3).Plan(before);
            File.WriteAllText(steps[1].Target, "conflict");
            try { RenameRule.Apply(steps); throw new Exception("collision missed"); } catch (IOException) { }
            Check(File.Exists(before[0].Path) && File.ReadAllText(steps[1].Target) == "conflict", "rollback");
            File.Delete(steps[1].Target); RenameRule.Apply(steps);
            Check(File.ReadAllText(Path.Combine(rename, "003-旅行-A.txt")) == "hello", "rename");
            p.Go(rename); await Ready(p, 2); p.grid.SelectedIndex = 0; w.TogglePreview(true);
            await Task.Delay(350); Check(w.inspector.Content is TextBox { Text: "hello" }, "text");
            var album = Directory.CreateDirectory(Path.Combine(path, "Album")).FullName;
            var images = Enumerable.Range(0, 9).Select(i =>
            {
                var canvas = new DrawingVisual();
                using (var dc = canvas.RenderOpen())
                {
                    var a = new[] { "#5363CF", "#0E857C", "#D3704A", "#8246AA", "#2777BE", "#A74662", "#356654", "#BC7544", "#714BC7" };
                    var b = new[] { "#75D4FF", "#97E5C7", "#FFDB91", "#ECA5D4", "#9FDDFF", "#FFA980", "#CCE896", "#FFE5AE", "#F4BFFF" };
                    var light = (Color)ColorConverter.ConvertFromString(b[i]);
                    dc.DrawRectangle(new LinearGradientBrush((Color)ColorConverter.ConvertFromString(a[i]), light, 70), null, new Rect(0, 0, 960, 640));
                    dc.DrawEllipse(new SolidColorBrush(Color.FromArgb(185, 255, 247, 213)), null, new Point(205 + i % 3 * 233, 215), 100, 100);
                    for (int j = 0; j < 3; j++)
                    {
                        var geo = new StreamGeometry();
                        using (var g = geo.Open())
                        {
                            g.BeginFigure(new Point(0, 640), true, true);
                            for (int x = 0; x <= 960; x += 8) g.LineTo(new Point(x, 310 + 90 * j + 90 * Math.Sin(x * .006 + i + j)), true, false);
                            g.LineTo(new Point(960, 640), true, false);
                        }
                        dc.DrawGeometry(new SolidColorBrush(Color.FromArgb((byte)(60 + j * 30), 13, 27, 61)), null, geo);
                    }
                }
                var bitmap = new RenderTargetBitmap(960, 640, 96, 96, PixelFormats.Pbgra32); bitmap.Render(canvas);
                var encoder = new JpegBitmapEncoder(); encoder.Frames.Add(BitmapFrame.Create(bitmap));
                using var memory = new MemoryStream(); encoder.Save(memory); return memory.ToArray();
            }).ToArray();
            await Task.Run(() => Parallel.For(0, 3000, new ParallelOptions { MaxDegreeOfParallelism = 4 }, i => File.WriteAllBytes(Path.Combine(album, $"风景 {i:D4}.jpg"), images[i % 9])));
            w.settings.Theme = 0; w.settings.Dark = false; w.ApplyTheme(); p.SetTiles(true);
            sw.Restart(); p.Go(album); await Ready(p, 3000);
            await w.Dispatcher.InvokeAsync(() => w.UpdateLayout(), DispatcherPriority.ContextIdle);
            Console.WriteLine($"gallery layout {sw.ElapsedMilliseconds}ms, decodes {Pictures.Decodes}");
            await Task.Delay(650);
            Console.WriteLine($"initial decodes {Pictures.Decodes}");
            Check(Pictures.Decodes is > 0 and < 60 && Pictures.Cached > 0, "lazy");
            Check(p.gallery.ItemContainerGenerator.ContainerFromIndex(2000) == null, "tile virtualization");
            p.gallery.SelectedIndex = 1; await Task.Delay(450);
            Check(w.inspector.Content is DockPanel, "photo preview");
            Capture("album");
            for (int i = 1; i <= 20; i++) { p.gallery.ScrollIntoView(p.gallery.Items[i * 140]); await Task.Delay(15); }
            await Task.Delay(500);
            Console.WriteLine($"after scroll {Pictures.Decodes}, cache {Pictures.Cached}");
            Check(p.gallery.ItemContainerGenerator.ContainerFromIndex(2800) != null, "gallery scroll");
            Check(Pictures.Decodes < 180, "cancel stale work");
            p.gallery.SelectedIndex = 2800;
            w.settings.Theme = 2; w.settings.Dark = true; w.ApplyTheme();
            w.Layout(2); w.panes[1].Go(rename); await Ready(w.panes[1], 2);
            await Task.Delay(400); Capture("gallery-dark");
            Check(p.gallery.ItemContainerGenerator.ContainerFromIndex(2800) != null, "resize anchor");
            p.SetTiles(false); Check(p.grid.SelectedIndex == 2800, "selection");
            p.SetTiles(true);
            await Task.WhenAll(p.gallery.Items.Cast<Entry>().Skip(200).Take(205).Select(e => Pictures.Get(e, true, default)));
            Check(Pictures.Cached is > 0 and <= 192 && Pictures.CacheBytes <= 24 * 1024 * 1024, "bounded cache");
            await Pictures.Get((Entry)p.gallery.Items[400], true, default);
            int decoded = Pictures.Decodes;
            await Pictures.Get((Entry)p.gallery.Items[400], true, default);
            Check(decoded == Pictures.Decodes, "cache hit");
            File.WriteAllText(Path.Combine(dest, "broken.jpg"), "invalid");
            p.Go(dest); await Ready(p, 1); p.gallery.SelectedIndex = 0; await Task.Delay(350);
            Check(w.inspector.Content is TextBlock warning && warning.Text.StartsWith("无法"), "broken image");
            p.Go(rename); await Ready(p, 2);
            w.ActivatePane(p); p.gallery.SelectAll(); Check(p.ChoiceCount == 2, "select");
            var dialog = new RenameWindow(w, Entry.Read(rename, default).ToArray()); dialog.Show();
            await Task.Delay(500);
            var visual = new RenderTargetBitmap(760, 560, 96, 96, PixelFormats.Pbgra32);
            visual.Render(dialog); var shot = new PngBitmapEncoder(); shot.Frames.Add(BitmapFrame.Create(visual));
            using (var output = File.Create("batch.png")) shot.Save(output);
            dialog.Close();
            w.Layout(1); w.settings.Theme = 0; w.settings.Dark = false; w.ApplyTheme();
            string sample = Directory.CreateDirectory(Path.Combine(path, "Documents")).FullName;
            void Document(string filename, params (string Part, string Text)[] parts)
            {
                using var zip = System.IO.Compression.ZipFile.Open(Path.Combine(sample, filename), System.IO.Compression.ZipArchiveMode.Create);
                foreach (var part in parts)
                {
                    using var writer = new StreamWriter(zip.CreateEntry(part.Part).Open());
                    writer.Write(part.Text);
                }
            }
            Document("Brief.docx", ("word/document.xml", "<w:document xmlns:w='test'><w:p><w:r><w:t>项目简报</w:t></w:r></w:p></w:document>"));
            Document("Data.xlsx", ("xl/workbook.xml", "<workbook xmlns:r='rel'><sheet name='销售' r:id='A'/></workbook>"),
                ("xl/_rels/workbook.xml.rels", "<Relationships><Relationship Id='A' Target='worksheets/sheet1.xml'/></Relationships>"),
                ("xl/worksheets/sheet1.xml", "<worksheet><row><c r='A1' t='s'><v>0</v></c><c r='B1'><v>358</v></c></row></worksheet>"),
                ("xl/sharedStrings.xml", "<sst><si><t>数据</t></si></sst>"));
            Document("Slides.pptx", ("ppt/presentation.xml", "<p xmlns:r='rel'><sldId id='12' r:id='A'/><sldId id='11' r:id='B'/></p>"),
                ("ppt/_rels/presentation.xml.rels", "<Relationships><Relationship Id='A' Target='slides/slide2.xml'/><Relationship Id='B' Target='slides/slide1.xml'/></Relationships>"),
                ("ppt/slides/slide2.xml", "<p><t>第一张</t></p>"), ("ppt/slides/slide1.xml", "<p><t>第二张</t></p>"));
            p.Go(sample); await Ready(p, 3);
            async Task Wait(Func<bool> ready, string message)
            {
                for (int i = 0; i < 100 && !ready(); i++) await Task.Delay(80);
                Check(ready(), message);
            }
            async Task Select(int n, string expected)
            {
                p.gallery.SelectedIndex = n;
                await Wait(() => w.inspector.Content is OfficePreview v && v.body.Text.Contains(expected), expected);
            }
            await Select(0, "项目简报"); await Select(1, "数据");
            Check(((OfficePreview)w.inspector.Content).body.Text.Contains("358"), "number");
            await Select(2, "第一张"); var slides = (OfficePreview)w.inspector.Content; slides.Show(1);
            await Wait(() => slides.body.Text.Contains("第二张"), "ppt order");
            Console.WriteLine("Office text passed");
            w.TextScale(18); w.UpdateLayout(); Check(p.grid.FontSize == 18, "font change");
            if (File.Exists("flow-test.pdf"))
            {
                var pdf = Directory.CreateDirectory(Path.Combine(path, "Reports")).FullName;
                File.Copy("flow-test.pdf", Path.Combine(pdf, "季度报告.pdf"));
                p.Go(pdf); await Ready(p, 1); p.gallery.SelectedIndex = 0;
                await Wait(() => w.inspector.Content is PdfView { Ready: true }, "pdf");
                var pages = (PdfView)w.inspector.Content; pages.Render(1);
                await Wait(() => pages.PageNumber == 2, "second page");
                Capture("pdf"); Console.WriteLine("PDF passed");
            }
            w.TextScale(15);
            if (File.Exists("flow-test.mp4")) await Videos(false);
            async Task Videos(bool isolated)
            {
                using var stats = Process.GetCurrentProcess();
                void Memory(string stage)
                {
                    stats.Refresh();
                    Console.WriteLine($"{stage}: working set {stats.WorkingSet64 / 1048576} MiB, private {stats.PrivateMemorySize64 / 1048576} MiB");
                }
                if (isolated)
                {
                    if (!File.Exists("flow-test.mp4")) throw new FileNotFoundException();
                    w.Layout(1); p.SetTiles(true); w.TogglePreview(true);
                    await Task.Delay(500); Memory("start");
                }
                var video = Directory.CreateDirectory(Path.Combine(path, "Clips")).FullName;
                for (int i = 0; i < 100; i++) File.Copy("flow-test.mp4", Path.Combine(video, $"Clip {i:D3}.mp4"));

                p.Go(video); await Ready(p, 100);
                await Task.Delay(1500);
                Check(MediaFrames.VideoRequests is > 0 and < 40, "lazy video");
                Console.WriteLine($"video requests {MediaFrames.VideoRequests}, estimated cache {Pictures.CacheBytes / 1024} KiB");
                Check(Pictures.CacheBytes <= 24 * 1024 * 1024, "cache budget");
                Memory("video grid"); var cover = await Pictures.Get((Entry)p.gallery.Items[0], true, default);
                Check(cover.PixelWidth > 0, "video thumbnail");
                p.gallery.SelectedIndex = 0;
                await Wait(() => w.inspector.Content is MovieView, "movie");
                var movie = (MovieView)w.inspector.Content;
                Check(movie.Player == null, "no autoplay"); movie.Toggle();
                await Wait(() => movie.Player?.Position.TotalSeconds > 0.2, "playback");
                movie.Toggle(); if (!isolated) Capture("video");
                p.gallery.SelectedIndex = 1;
                Check(movie.Player == null, "closed player");
                using var proc = Process.GetCurrentProcess();
                for (int i = 1; i <= (isolated ? 12 : 5); i++)
                {
                    await Wait(() => w.inspector.Content is MovieView, "next preview");
                    var next = (MovieView)w.inspector.Content;
                    next.Toggle();
                    await Wait(() => next.Player?.Position.TotalSeconds > 0.2, "next movie");
                    p.gallery.SelectedIndex = i + 1;
                    Check(next.Player == null, "release");
                    await Task.Delay(120); proc.Refresh();
                    Console.WriteLine($"switch {i} working set {proc.WorkingSet64 / 1048576} MiB private {proc.PrivateMemorySize64 / 1048576} MiB");
                }
                w.TogglePreview(false); Console.WriteLine("playback passed");
                w.WindowState = WindowState.Minimized; await Task.Delay(300);
                Check(Pictures.Cached == 0 && Pictures.CacheBytes == 0, "trim cache");
                w.WindowState = WindowState.Normal; await Task.Delay(700); Memory("end");
            }
            Console.WriteLine("PASS"); code = 0;
        }
        catch (Exception e) { Console.WriteLine(e); }
        finally
        {
            foreach (var pane in w.panes) pane.Suspend();
            Directory.Delete(path, true);
            Application.Current.Shutdown(code);
        }
    }
}

