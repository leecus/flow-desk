using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Threading;
using System.Text.Json;

namespace FlowDesk;

record Entry(string Name, string Path, bool Folder, long Bytes, DateTime Modified)
{
    public bool IsMovie => MediaFrames.Video(this);
    public string Size => Folder ? "—" : Format(Bytes);
    public static string Format(long bytes)
    {
        double n = bytes;
        int i = 0;
        while (n >= 1024 && i < 4) { n /= 1024; i++; }
        return $"{n:0.#} {"B KB MB GB TB".Split()[i]}";
    }
    public string Category => Folder ? "Folder" : System.IO.Path.GetExtension(Name).ToLowerInvariant() switch
    {
        ".jpg" or ".jpeg" or ".png" or ".gif" or ".webp" or ".bmp" or ".heic" or ".ico" or ".tif" or ".tiff" => "Image",
        ".mp4" or ".m4v" or ".avi" or ".mov" or ".mkv" or ".webm" or ".wmv" or ".mpg" or ".mpeg" or ".3gp" or ".m2ts" => "Video",
        ".wav" or ".mp3" or ".flac" or ".aac" or ".ogg" or ".m4a" => "Audio",
        ".pdf" => "Pdf",
        ".xlsx" or ".xls" or ".xlsm" or ".csv" => "Sheet",
        ".pptx" or ".ppt" or ".pptm" => "Slide",
        ".zip" or ".7z" or ".rar" or ".tar" or ".gz" => "Archive",
        ".cs" or ".cpp" or ".c" or ".h" or ".js" or ".ts" or ".py" or ".html" or ".css" or ".json" or ".xml" or ".yaml" or ".yml" or ".xaml" or ".ps1" or ".sql" => "Code",
        _ => "Doc"
    };
    public string Glyph => Folder ? "\uE8D5" : System.IO.Path.GetExtension(Name).ToLowerInvariant() switch
    {
        ".jpg" or ".jpeg" or ".png" or ".gif" or ".webp" => "\uEB9F",
        ".doc" or ".docx" or ".pdf" => "\uE8A5",
        ".xlsx" or ".xls" => "\uE80A",
        ".pptx" or ".ppt" => "\uE7F4",
        ".mp4" or ".avi" or ".mov" or ".mkv" or ".webm" or ".wmv" => "\uE714",
        ".wav" or ".mp3" or ".flac" => "\uE8D6",
        ".zip" or ".7z" or ".rar" => "\uF012",
        ".exe" or ".msi" => "\uECAA",
        ".cs" or ".cpp" or ".js" or ".py" or ".html" => "\uE943",
        _ => "\uE8A5"
    };

    public static List<Entry> Read(string path, CancellationToken token)
    {
        var entries = new List<Entry>();
        foreach (var item in new DirectoryInfo(path).EnumerateFileSystemInfos("*",
            new EnumerationOptions { IgnoreInaccessible = false, AttributesToSkip = FileAttributes.Hidden | FileAttributes.System }))
        {
            token.ThrowIfCancellationRequested();
            try
            {
                entries.Add(new(item.Name, item.FullName, item is DirectoryInfo,
                    item is FileInfo f ? f.Length : 0, item.LastWriteTime));
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }
        return entries;
    }

    public static Entry[] View(List<Entry> source, string query, int column, bool descending, CancellationToken token)
    {
        var items = source.Where(e =>
        {
            token.ThrowIfCancellationRequested();
            return e.Name.Contains(query, StringComparison.OrdinalIgnoreCase);
        }).ToArray();
        Array.Sort(items, (a, b) =>
        {
            if (a.Folder != b.Folder) return a.Folder ? -1 : 1;
            int c = column switch { 1 => a.Modified.CompareTo(b.Modified), 2 => a.Bytes.CompareTo(b.Bytes), _ => 0 };
            if (c == 0) c = StringComparer.OrdinalIgnoreCase.Compare(a.Name, b.Name);
            return descending ? -c : c;
        });
        return items;
    }
}

class Settings
{
    public bool[] Gallery { get; set; } = [];
    public int TextSize { get; set; } = 15;
    public bool Dark { get; set; }
    public int Theme { get; set; }
    public int Layout { get; set; } = 2;
    public List<string[]> Tabs { get; set; } = new();
    public int[] Selected { get; set; } = [];
    public List<string> Pins { get; set; } = new();
    static readonly string FileName = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "FlowDesk", "settings.json");
    public static Settings Load()
    {
        try { return JsonSerializer.Deserialize<Settings>(File.ReadAllText(FileName)) ?? new(); }
        catch { return new(); }
    }
    public void Save()
    {
        Directory.CreateDirectory(Path.GetDirectoryName(FileName)!);
        string tmp = FileName + Guid.NewGuid();
        File.WriteAllText(tmp, JsonSerializer.Serialize(this));
        File.Move(tmp, FileName, true);
    }
}

static class Shell
{
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct Operation
    {
        public IntPtr owner;
        public uint action;
        [MarshalAs(UnmanagedType.LPWStr)] public string from;
        [MarshalAs(UnmanagedType.LPWStr)] public string? to;
        public ushort flags;
        public int aborted;
        public IntPtr mappings, title;
    }
    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    static extern int SHFileOperationW(ref Operation op);

    public static Task Run(IntPtr owner, uint action, string[] paths, string? destination)
    {
        var completion = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        var worker = new Thread(() =>
        {
            try
            {
                var op = new Operation
                {
                    owner = owner,
                    action = action,
                    from = string.Join('\0', paths) + "\0\0",
                    to = destination == null ? null : destination + "\0\0",
                    flags = 0x40
                };
                int code = SHFileOperationW(ref op);
                if (code != 0 && op.aborted == 0) throw new IOException($"Windows 操作失败 (0x{code:X})，请检查目标目录与路径长度。");
                completion.SetResult();
            }
            catch (Exception e) { completion.SetException(e); }
        });
        worker.SetApartmentState(ApartmentState.STA);
        worker.Start();
        return completion.Task;
    }
}
