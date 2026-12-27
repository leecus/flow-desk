using System.Windows.Data;
using System.Text.RegularExpressions;
namespace FlowDesk;

record RenameStep(Entry Item, string Name, string Problem)
{
    public string Original => Item.Name;
    public bool Changed => Original != Name;
    public string Target => Path.Combine(Path.GetDirectoryName(Item.Path)!, Name);
    public string State => Problem != "" ? Problem : Changed ? "待修改" : "保持原名";
}
record RenameRule(string Pattern, string Find, string Replace, int Start)
{
    static readonly Regex reserved = new(@"^(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³]|CONIN\$|CONOUT\$) *(?:\.|$)", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
    static readonly char[] invalid = Path.GetInvalidFileNameChars();
    public RenameStep[] Plan(Entry[] items, CancellationToken token = default)
    {
        var used = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        return items.Select((e, i) =>
        {
            token.ThrowIfCancellationRequested();
            string ext = e.Folder || e.Name.LastIndexOf('.') <= 0 ? "" : Path.GetExtension(e.Name);
            string stem = e.Name[..(e.Name.Length - ext.Length)];
            if (Find != "") stem = stem.Replace(Find, Replace, StringComparison.Ordinal);
            string name = Pattern.Replace("{n}", ((long)Start + i).ToString("D3")).Replace("{name}", stem) + ext;
            string problem = "";
            if (name.Length > 255 || name.Length == 0 || name.EndsWith(' ') || name.EndsWith('.') || name.IndexOfAny(invalid) >= 0 || reserved.IsMatch(name)) problem = "名称无效";
            else if (!used.Add(name)) problem = "名称重复";
            else if (name != e.Name)
            {
                string dest = Path.Combine(Path.GetDirectoryName(e.Path)!, name);
                if (File.Exists(dest) || Directory.Exists(dest)) problem = "目标已存在";
            }
            return new RenameStep(e, name, problem);
        }).ToArray();
    }
    public static void Apply(RenameStep[] steps)
    {
        if (steps.Any(s => s.Problem != "")) throw new IOException("请先解决命名冲突");
        var done = new Stack<RenameStep>();
        static void Move(bool folder, string from, string to)
        {
            if (folder) Directory.Move(from, to); else File.Move(from, to);
        }
        try
        {
            foreach (var step in steps.Where(s => s.Changed))
            {
                var item = step.Item;
                FileSystemInfo current = item.Folder ? new DirectoryInfo(item.Path) : new FileInfo(item.Path);
                if (!current.Exists || current.LastWriteTime != item.Modified || current is FileInfo f && f.Length != item.Bytes)
                    throw new IOException("文件已发生变化，请刷新后再试。\n" + item.Path);
                Move(item.Folder, item.Path, step.Target); done.Push(step);
            }
        }
        catch (Exception e)
        {
            List<string> failed = [];
            foreach (var step in done)
            {
                try { Move(step.Item.Folder, step.Target, step.Item.Path); }
                catch { failed.Add(step.Target); }
            }
            throw new IOException(e.Message + "\n" + (failed.Count == 0 ? "已撤回本次修改。" : "以下项目无法恢复，请检查：\n" + string.Join("\n", failed)), e);
        }
    }
}

class RenameWindow : Window
{
    readonly TextBox pattern = new() { Text = "{name}_{n}" }, find = new(), replace = new(), start = new() { Text = "1" };
    readonly DataGrid table = new()
    {
        IsReadOnly = true,
        AutoGenerateColumns = false,
        CanUserAddRows = false,
        HeadersVisibility = DataGridHeadersVisibility.Column,
        GridLinesVisibility = DataGridGridLinesVisibility.None,
        BorderThickness = new(0),
        RowHeight = 34,
        CanUserSortColumns = false
    };
    readonly Button apply;
    readonly TextBlock summary = Label("", "Sub");
    readonly Entry[] items;
    CancellationTokenSource? updating;
    RenameStep[] plan = [];
    bool working;
    internal RenameWindow(MainWindow host, Entry[] entries)
    {
        items = entries; Owner = host; Title = "FlowDesk   ·   批量重命名"; Width = 760; Height = 560; MinWidth = 620; MinHeight = 440;
        WindowStartupLocation = WindowStartupLocation.CenterOwner; ShowInTaskbar = false; this.Paint("Base");
        var body = new DockPanel { Margin = new(22) }; Content = Box(body, "Base", 0);
        body.Add(Label("批量重命名", "Ink", 20, true));
        var description = body.Add(Label("{name} 代表原名，{n} 按显示顺序编号，例如 001。自动保留扩展名。", "Sub"));
        description.Margin = new(0, 8, 0, 14);
        var fields = new Grid(); body.Add(fields);
        void Field(string title, TextBox input, int weight)
        {
            int col = fields.ColumnDefinitions.Count;
            fields.ColumnDefinitions.Add(new() { Width = new GridLength(weight, GridUnitType.Star) });
            var block = new StackPanel { Margin = new(0, 0, 10, 14) };
            block.Children.Add(Label(title, "Sub", 12)); input.Height = 30; input.MaxLength = 255;
            var box = Box(input, "Card", 7, 3); box.Margin = new(0, 5, 0, 0); block.Children.Add(box);
            Grid.SetColumn(block, col); fields.Children.Add(block);
            input.TextChanged += (_, _) => Update();
        }
        Field("命名格式", pattern, 3); Field("查找原名中的文字", find, 2); Field("替换为", replace, 2); Field("起始值", start, 1);
        var footer = body.Add(new DockPanel { Margin = new(0, 14, 0, 0) }, Dock.Bottom);
        apply = footer.Add(Btn("\uE73E", "应用修改", Apply, "确认批量重命名", "Accent").Paint("Tint"), Dock.Right); apply.IsEnabled = false;
        footer.Add(Btn("", "取消", () => { if (!working) Close(); }), Dock.Right); footer.Add(summary);
        void Column(string title, string property, int scale)
        {
            var style = new Style(typeof(TextBlock)); style.Setters.Add(new Setter(TextBlock.TextTrimmingProperty, TextTrimming.CharacterEllipsis));
            style.Setters.Add(new Setter(ToolTipProperty, new Binding(property)));
            table.Columns.Add(new DataGridTextColumn { Header = title, Binding = new Binding(property), ElementStyle = style, Width = new DataGridLength(scale, DataGridLengthUnitType.Star) });
        }
        Column("原名称", "Original", 3); Column("新名称", "Name", 3); Column("状态", "State", 2);
        body.Add(Box(table.Paint("Card"), "Card", 10, 6));
        Closing += (_, e) => { if (working) e.Cancel = true; else updating?.Cancel(); };
        Loaded += (_, _) => Update();
    }
    async void Update()
    {
        updating?.Cancel(); updating = new(); var token = updating.Token;
        apply.IsEnabled = false; summary.Text = "正在检查…"; table.ItemsSource = null;
        if (!int.TryParse(start.Text, out int first) || first < 0 || pattern.Text == "") { summary.Text = "请填写格式和非负整数起始值"; return; }
        var rule = new RenameRule(pattern.Text, find.Text, replace.Text, first);
        try
        {
            await Task.Delay(160, token);
            var result = await Task.Run(() => rule.Plan(items, token), token);
            if (token.IsCancellationRequested) return;
            plan = result; table.ItemsSource = plan;
            int bad = plan.Count(x => x.Problem != ""), changes = plan.Count(x => x.Changed);
            summary.Text = bad > 0 ? $"有 {bad} 项冲突或名称无效" : $"将修改 {changes} / {plan.Length} 项";
            apply.IsEnabled = bad == 0 && changes > 0;
        }
        catch (OperationCanceledException) { }
        catch (Exception e) { if (!token.IsCancellationRequested) summary.Text = e.Message; }
    }
    async void Apply()
    {
        if (working || !apply.IsEnabled) return;
        working = true; ((UIElement)Content).IsEnabled = false; summary.Text = "正在重命名…";
        try { await Task.Run(() => RenameRule.Apply(plan)); }
        catch (Exception e) { Error(e); }
        finally { working = false; DialogResult = true; }
    }
}
