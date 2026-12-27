using System.IO.Compression;
using System.Text;
using System.Xml;
using System.Runtime.InteropServices;

namespace FlowDesk;

sealed class OfficePreview : DockPanel
{
    static readonly SemaphoreSlim reader = new(1);
    internal static bool Supports(string type) => type is "DOCX" or "DOCM" or "DOC" or "PPTX" or "PPTM" or "PPT" or "XLSX" or "XLSM" or "XLS";
    internal readonly TextBox body = new()
    {
        IsReadOnly = true,
        IsUndoEnabled = false,
        TextWrapping = TextWrapping.Wrap,
        VerticalContentAlignment = VerticalAlignment.Top,
        VerticalScrollBarVisibility = ScrollBarVisibility.Auto
    };
    readonly TextBlock title = Label("读取中…", "Sub", 12);
    readonly Button prev, next;
    readonly CancellationToken token;
    readonly string path, type;
    int index;
    public OfficePreview(string path, string type, CancellationToken token)
    {
        this.path = path; this.type = type; this.token = token;
        var controls = new DockPanel { Margin = new Thickness(0, 8, 0, 0) };
        this.Add(controls, Dock.Bottom);
        prev = controls.Add(Btn("\uE76B", "", () => Show(index - 1), "上一项", "Sub"), Dock.Left); prev.MinHeight = 24; prev.Padding = new Thickness(7, 2, 7, 2);
        next = controls.Add(Btn("\uE76C", "", () => Show(index + 1), "下一项", "Sub"), Dock.Right); next.MinHeight = 24; next.Padding = new Thickness(7, 2, 7, 2);
        title.TextAlignment = TextAlignment.Center; title.TextTrimming = TextTrimming.CharacterEllipsis; title.Margin = new Thickness(6, 0, 6, 0);
        controls.Add(title); this.Add(body);
        if (type.StartsWith("XLS"))
        {
            body.TextWrapping = TextWrapping.NoWrap; body.HorizontalScrollBarVisibility = ScrollBarVisibility.Auto;
            body.FontFamily = new FontFamily("Consolas, Microsoft YaHei UI");
        }
        Show(0);
    }
    internal async void Show(int target)
    {
        prev.IsEnabled = next.IsEnabled = false;
        try
        {
            await reader.WaitAsync(token);
            try
            {
                var result = await Task.Run(() => Read(path, type, target, token), token);
                if (token.IsCancellationRequested) return;
                index = target; title.Text = result.Title; title.ToolTip = result.Title;
                body.Text = string.IsNullOrWhiteSpace(result.Text) ? "此页没有可提取的文字" : result.Text;
                body.ScrollToHome();
                prev.IsEnabled = index > 0; next.IsEnabled = index + 1 < result.Count;
                if (result.Count == 1) prev.Visibility = next.Visibility = Visibility.Collapsed;
            }
            finally { reader.Release(); }
        }
        catch (OperationCanceledException) { }
        catch (Exception)
        {
            if (token.IsCancellationRequested) return;
            title.Text = "内容预览不可用";
            body.Text = "请检查文档是否加密、损坏或超出预览限制。旧格式需要系统安装对应的 Office 文本筛选器。";
            prev.IsEnabled = target > 0; index = target;
        }
    }
    const int Limit = 24576;
    static XmlReader Open(ZipArchive zip, string part)
    {
        var entry = zip.GetEntry(part) ?? throw new InvalidDataException();
        return XmlReader.Create(entry.Open(), new XmlReaderSettings
        {
            DtdProcessing = DtdProcessing.Prohibit,
            XmlResolver = null,
            MaxCharactersInDocument = 12_000_000,
            CloseInput = true,
            IgnoreComments = true
        });
    }
    static List<(string Label, string Part)> Sections(ZipArchive zip, bool slides, CancellationToken token)
    {
        string folder = slides ? "ppt/" : "xl/", file = slides ? "presentation.xml" : "workbook.xml";
        var links = new Dictionary<string, string>();
        using (var rel = Open(zip, folder + "_rels/" + file + ".rels"))
        {
            while (rel.Read())
            {
                token.ThrowIfCancellationRequested();
                if (rel.NodeType != XmlNodeType.Element || rel.LocalName != "Relationship" || rel.GetAttribute("TargetMode") == "External") continue;
                string target = rel.GetAttribute("Target") ?? "";
                if (links.Count >= 10000) throw new InvalidDataException();
                links[rel.GetAttribute("Id") ?? ""] = target.StartsWith('/') ? target[1..] : folder + target;
            }
        }
        List<(string, string)> parts = [];
        using var xml = Open(zip, folder + file);
        while (xml.Read() && parts.Count < 4096)
        {
            token.ThrowIfCancellationRequested();
            if (xml.NodeType != XmlNodeType.Element || xml.LocalName != (slides ? "sldId" : "sheet")) continue;
            string label = slides ? "幻灯片" : xml.GetAttribute("name") ?? "工作表";
            while (xml.MoveToNextAttribute())
                if (xml.LocalName == "id" && xml.NamespaceURI != "" && links.TryGetValue(xml.Value, out var part))
                {
                    if (part.StartsWith(slides ? "ppt/slides/" : "xl/worksheets/", StringComparison.Ordinal)) parts.Add((label, part));
                    break;
                }
            xml.MoveToElement();
        }
        return parts;
    }
    internal static (string Text, string Title, int Count) Read(string path, string type, int index, CancellationToken token)
    {
        if (type is "DOC" or "PPT" or "XLS") return (LegacyText.Extract(path, token), "文本摘录", 1);
        using var file = Pictures.Read(path);
        using var zip = new ZipArchive(file, ZipArchiveMode.Read);
        bool word = type.StartsWith("DOC"), slides = type.StartsWith("PPT");
        var sections = word ? new List<(string Label, string Part)> { ("正文摘录", "word/document.xml") } : Sections(zip, slides, token);
        var section = sections[index];
        string title = section.Label + (word ? "" : $"  {index + 1}/{sections.Count}");
        using var xml = Open(zip, section.Part);
        if (!word && !slides) return (Sheet(zip, xml, token), title, sections.Count);
        var text = new StringBuilder();
        while (text.Length < Limit && xml.Read())
        {
            token.ThrowIfCancellationRequested();
            if (xml.NodeType == XmlNodeType.EndElement && xml.LocalName == "p") text.AppendLine();
            if (xml.NodeType != XmlNodeType.Element) continue;
            if (xml.LocalName == "br") text.AppendLine();
            if (xml.LocalName == "tab") text.Append('\t');
            if (xml.LocalName == "t" && !xml.IsEmptyElement && xml.Read() && xml.HasValue)
                text.Append(xml.Value.AsSpan(0, Math.Min(xml.Value.Length, Limit - text.Length)));
        }
        if (text.Length >= Limit) text.AppendLine("\n… 已截取前 24,576 个字符");
        return (text.ToString(), title, sections.Count);
    }

    // Store only cells in the first 100 rows and resolve just their shared strings.
    static string Sheet(ZipArchive zip, XmlReader sheet, CancellationToken token)
    {
        var cells = new List<(string Address, string Value, int Key)>();
        var strings = new Dictionary<int, string>();
        int rows = 0, col = 0;
        while (sheet.Read())
        {
            token.ThrowIfCancellationRequested();
            if (sheet.NodeType != XmlNodeType.Element) continue;
            if (sheet.LocalName == "row") { col = 0; if (++rows > 100) break; }
            if (sheet.LocalName != "c" || ++col > 12 || cells.Count >= 1200) continue;
            string address = sheet.GetAttribute("r") ?? "";
            string? kind = sheet.GetAttribute("t");
            using var cell = sheet.ReadSubtree();
            var value = Values(cell, token);
            int key = -1;
            if (kind == "s" && int.TryParse(value, out int k)) { key = k; strings[k] = "…"; }
            if (kind == "b") value = value == "1" ? "TRUE" : "FALSE";
            cells.Add((address, value, key));
        }
        if (strings.Count > 0)
        {
            using var table = Open(zip, "xl/sharedStrings.xml");
            int n = 0, last = strings.Keys.Max();
            while (n <= last && table.Read())
            {
                token.ThrowIfCancellationRequested();
                if (table.NodeType != XmlNodeType.Element || table.LocalName != "si") continue;
                if (strings.ContainsKey(n))
                {
                    using var text = table.ReadSubtree(); strings[n] = Values(text, token);
                }
                n++;
            }
        }
        var output = new StringBuilder(); string previous = "";
        foreach (var cell in cells)
        {
            string row = new string(cell.Address.Where(char.IsDigit).ToArray());
            if (row != previous && output.Length > 0) output.AppendLine();
            previous = row;
            output.Append(cell.Address).Append("  ").Append(cell.Key < 0 ? cell.Value : strings[cell.Key]).Append("    ");
            if (output.Length >= Limit) break;
        }
        if (rows > 100 || output.Length >= Limit) output.AppendLine("\n… 已截断");
        return output.ToString();
    }
    static string Values(XmlReader xml, CancellationToken token)
    {
        var text = new StringBuilder();
        while (xml.Read() && text.Length < 256)
        {
            token.ThrowIfCancellationRequested();
            if (xml.NodeType == XmlNodeType.Element && xml.LocalName is "t" or "v" && !xml.IsEmptyElement && xml.Read() && xml.HasValue)
                text.Append(xml.Value.AsSpan(0, Math.Min(256 - text.Length, xml.Value.Length)));
        }
        return text.ToString();
    }
}

static class LegacyText
{
    [ComImport, Guid("89BCB740-6119-101A-BCB7-00DD010655AF"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IFilter
    {
        [PreserveSig] int Init(uint flags, uint count, IntPtr attributes, out uint output);
        [PreserveSig] int GetChunk(IntPtr chunk);
        [PreserveSig] int GetText(ref uint count, [Out, MarshalAs(UnmanagedType.LPArray, SizeParamIndex = 0, ArraySubType = UnmanagedType.U2)] char[] buffer);
    }
    [DllImport("query.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    static extern int LoadIFilter(string file, IntPtr outer, out IFilter filter);
    public static string Extract(string path, CancellationToken token)
    {
        Marshal.ThrowExceptionForHR(LoadIFilter(path, IntPtr.Zero, out var filter));
        var chunk = Marshal.AllocHGlobal(128);
        try
        {
            Marshal.ThrowExceptionForHR(filter.Init(0, 0, IntPtr.Zero, out _));
            var text = new StringBuilder(); var buffer = new char[1024];
            for (int i = 0; i < 4096 && text.Length < 24576 && filter.GetChunk(chunk) == 0; i++)
            {
                token.ThrowIfCancellationRequested();
                if ((Marshal.ReadInt32(chunk, 8) & 1) == 0) continue;
                while (text.Length < 24576)
                {
                    token.ThrowIfCancellationRequested();
                    uint length = (uint)buffer.Length;
                    int result = filter.GetText(ref length, buffer);
                    if (result < 0 || length == 0) break;
                    text.Append(buffer, 0, (int)Math.Min(length, buffer.Length)); if (result != 0) break;
                }
                text.AppendLine();
            }
            if (text.Length == 0) throw new InvalidDataException();
            return text.ToString();
        }
        finally { Marshal.FreeHGlobal(chunk); Marshal.ReleaseComObject(filter); }
    }
}
