global using System.Windows;
global using System.Windows.Controls;
global using System.Windows.Media;
global using System.Windows.Input;
global using System.IO;
global using static FlowDesk.UI;
using System.Windows.Interop;
using System.Runtime.InteropServices;

namespace FlowDesk;

static class UI
{
    public static T Paint<T>(this T c, string color, DependencyProperty? property = null) where T : FrameworkElement
    {
        c.SetResourceReference(property ?? (c is Border ? Border.BackgroundProperty : c is Panel ? Panel.BackgroundProperty : Control.BackgroundProperty), color);
        return c;
    }
    public static TextBlock Label(string s, string color = "Ink", double size = 13, bool bold = false) =>
        new TextBlock { Text = s, FontSize = size, FontWeight = bold ? FontWeights.SemiBold : FontWeights.Normal, VerticalAlignment = VerticalAlignment.Center }
        .Paint(color, TextBlock.ForegroundProperty).Paint(size == 12 ? "SmallText" : size == 13 ? "BodyText" : size == 15 ? "HeadingText" : size == 16 ? "TitleText" : "BrandText", TextBlock.FontSizeProperty);
    public static TextBlock Icon(string code, string color = "Ink", double size = 15)
    {
        var i = Label(code, color, size); i.FontSize = size; i.FontFamily = new FontFamily("Segoe MDL2 Assets"); return i;
    }
    public static Button Btn(string icon, string text, Action click, string tip = "", string color = "Ink")
    {
        var row = Row();
        if (icon != "") row.Children.Add(Icon(icon, color));
        if (text != "")
        {
            var t = Label(text, color); t.Margin = new Thickness(icon == "" ? 0 : 8, 0, 0, 0); row.Children.Add(t);
        }
        var b = new Button { Content = row, ToolTip = tip == "" ? text : tip, VerticalAlignment = VerticalAlignment.Center, MinHeight = 30 };
        b.Click += (_, _) => click();
        return b;
    }
    public static StackPanel Row() => new() { Orientation = Orientation.Horizontal };
    public static T Add<T>(this DockPanel p, T item, Dock side = Dock.Top) where T : UIElement
    { DockPanel.SetDock(item, side); p.Children.Add(item); return item; }
    public static Border Box(UIElement child, string color = "Card", int radius = 8, int pad = 0) =>
        new Border { Child = child, CornerRadius = new(radius), Padding = new(pad) }.Paint(color);
    public static string Home => Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
    public static string Downloads => Path.Combine(Home, "Downloads");
    public static string Short(string path) => Path.GetFileName(path.TrimEnd('\\')) is { Length: > 0 } s ? s : path;
    public static void Error(Exception e) => MessageBox.Show(e.Message, "FlowDesk", MessageBoxButton.OK, MessageBoxImage.Warning);
}

class MainWindow : Window
{
    [STAThread]
    static int Main(string[] args)
    {
        var app = new Application();
        app.Resources.MergedDictionaries.Add(new ResourceDictionary { Source = new Uri("/FlowDesk;component/Styles.xaml", UriKind.Relative) });
        bool test = args.Contains("--verify");
        var window = new MainWindow(test);
        if (test) window.Loaded += async (_, _) => await Verify.Run(window);
        return app.Run(window);
    }
    readonly TextBlock fontValue = Label("", "Sub", 12);
    internal void TextScale(int size)
    {
        settings.TextSize = Math.Clamp(size, 13, 18);
        double value = settings.TextSize;
        var resources = Application.Current.Resources;
        resources["BodyText"] = value; resources["SmallText"] = value - 1; resources["HeadingText"] = value + 2;
        resources["TitleText"] = value + 3; resources["BrandText"] = value + 6;
        FontSize = value; fontValue.Text = value.ToString();
        foreach (var p in panes) p.ResizeText(value);
    }
    internal Settings settings;
    internal List<Pane> panes = new();
    internal Pane active = null!;
    internal readonly Inspector inspector;
    readonly Button previewButton;
    readonly Grid area = new();
    readonly StackPanel sidebar = new(), layouts = Row(), themes = Row();
    readonly DockPanel top = new();
    readonly TextBlock status = Label("就绪", "Sub", 12);
    readonly bool testing;
    bool busy;
    [DllImport("dwmapi.dll")]
    static extern int DwmSetWindowAttribute(IntPtr hwnd, int key, ref int value, int size);
    internal MainWindow(bool test)
    {
        testing = test;
        settings = test ? new() : Settings.Load();
        Title = "FlowDesk   ·   文件管理器"; Width = 1280; Height = 800; MinWidth = 980; MinHeight = 540;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        FontFamily = new FontFamily("Segoe UI, Microsoft YaHei UI"); TextScale(settings.TextSize);
        TextOptions.SetTextFormattingMode(this, TextFormattingMode.Display);
        this.Paint("Base"); this.Paint("Ink", ForegroundProperty);
        var root = new DockPanel().Paint("Base"); Content = root;
        top.Height = 62; top.Margin = new Thickness(20, 0, 16, 0); root.Add(top);
        var brand = Row(); brand.Width = 180;
        var mark = Icon("\uECA5", "Accent", 21);
        brand.Children.Add(Box(mark, "Tint", 10, 8));
        brand.VerticalAlignment = VerticalAlignment.Center;
        brand.Children.Add(Label("  FlowDesk", "Ink", 20, true));
        top.Add(brand, Dock.Left); top.Add(themes, Dock.Right); var segment = Box(layouts, "Card", 10, 4); segment.VerticalAlignment = VerticalAlignment.Center; top.Add(segment, Dock.Left);
        var fontRow = Row();
        fontRow.Children.Add(Btn("", "A−", () => TextScale(settings.TextSize - 1), "减小字号"));
        fontRow.Children.Add(fontValue);
        fontRow.Children.Add(Btn("", "A+", () => TextScale(settings.TextSize + 1), "增大字号"));
        var fontBox = Box(fontRow, "Card", 9, 2); fontBox.VerticalAlignment = VerticalAlignment.Center; fontBox.Margin = new(0, 0, 15, 0);
        top.Add(fontBox, Dock.Right);
        top.Add(new Border());
        var side = new DockPanel { Width = 193, Margin = new Thickness(8, 0, 4, 10) };
        root.Add(side, Dock.Left);
        side.Add(Btn("\uE728", "收藏当前目录", Pin, "添加或移除当前目录", "Accent"), Dock.Bottom);
        side.Add(new ScrollViewer { Content = sidebar, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });
        var bar = new DockPanel { Margin = new Thickness(6, 0, 16, 8) };
        root.Add(bar);
        var commands = Row();
        commands.Children.Add(Btn("\uE8F4", "新建", () => active.Edit(true), "新建文件夹  Ctrl+Shift+N", "Accent").Paint("Tint"));
        commands.Children.Add(Btn("\uE8C6", "剪切", () => active.Copy(true), "Ctrl+X"));
        commands.Children.Add(Btn("\uE8C8", "复制", () => active.Copy(false), "Ctrl+C"));
        commands.Children.Add(Btn("\uE77F", "粘贴", () => active.Paste(), "Ctrl+V"));
        commands.Children.Add(Btn("\uE8AC", "重命名", () => active.Edit(false), "F2"));
        commands.Children.Add(Btn("\uE74D", "删除", () => active.Delete(), "Delete"));
        commands.Children.Insert(5, Btn("\uE8D2", "批量重命名", () => active.Batch(), "批量重命名  Ctrl+Shift+R"));
        foreach (int index in new[] { 1, 5, 8 }) commands.Children.Insert(index, new Border { Width = 1, Height = 18, Margin = new Thickness(6, 0, 6, 0) }.Paint("Line"));
        var toolbar = new DockPanel();
        previewButton = toolbar.Add(Btn("\uE890", "预览", () => TogglePreview(), "文件预览  空格 / Alt+P", "Accent"), Dock.Right);
        toolbar.Add(Btn("\uE838", "", () => active.Explore(), "在资源管理器中打开"), Dock.Right);
        toolbar.Add(new Viewbox { Child = commands, StretchDirection = StretchDirection.DownOnly, HorizontalAlignment = HorizontalAlignment.Left });
        var tools = bar.Add(Box(toolbar, "Card", 12, 8)); tools.Margin = new Thickness(3, 0, 3, 9);
        status.Margin = new Thickness(4, 3, 0, 0); bar.Add(status, Dock.Bottom);
        inspector = new Inspector(() => TogglePreview(false)) { Visibility = Visibility.Collapsed };
        bar.Add(inspector, Dock.Right);
        bar.Add(area);
        void Fit()
        {
            side.Visibility = inspector.Visibility == Visibility.Visible && ActualWidth < 1140 ? Visibility.Collapsed : Visibility.Visible;
            inspector.Width = Math.Clamp(ActualWidth * 0.26, 268, 430);
        }
        SizeChanged += (_, _) => Fit(); inspector.IsVisibleChanged += (_, _) => Fit();
        for (int i = 0; i < 4; i++) panes.Add(new Pane(this, i));
        active = panes[0]; TextScale(settings.TextSize);
        ApplyTheme(); BuildSide(); Loaded += (_, _) => Layout(settings.Layout);
        SourceInitialized += (_, _) => Caption();
        StateChanged += (_, _) => Pictures.SetMinimized(WindowState == WindowState.Minimized);
        PreviewKeyDown += Keys;
        Closing += (_, e) =>
        {
            if (busy) { e.Cancel = true; status.Text = "请等待文件操作完成后再关闭窗口"; return; }
            if (!testing)
            {
                settings.Gallery = panes.Select(p => p.Tiles).ToArray();
                settings.Tabs = panes.Select(p => p.Paths).ToList();
                settings.Selected = panes.Select(p => p.Current).ToArray();
                try { settings.Save(); } catch (Exception ex) { Error(ex); }
            }
            inspector.Display(null, 0); foreach (var p in panes) p.Suspend();
        };
    }
    void Caption()
    {
        int dark = settings.Dark ? 1 : 0;
        var h = new WindowInteropHelper(this).Handle;
        if (h != IntPtr.Zero) DwmSetWindowAttribute(h, 20, ref dark, 4);
    }
    internal void ApplyTheme()
    {
        int i = settings.Theme = Math.Clamp(settings.Theme, 0, 2);
        bool dark = settings.Dark;
        string[] names = ["海蓝", "松绿", "紫藤"];
        string[] accents = dark ? ["92B9FF", "65DDC0", "C8ACFF"] : ["245AC9", "087865", "7740C4"];
        string[] tints = dark ? ["253F68", "174C45", "443260"] : ["DDEAFF", "CFF3E9", "EDE2FF"];
        void Set(string key, string hex) => Application.Current.Resources[key] = new SolidColorBrush((Color)ColorConverter.ConvertFromString("#" + hex));
        Set("Accent", accents[i]); Set("Tint", tints[i]);
        Set("Base", dark ? new[] { "131A26", "111F1E", "1C1826" }[i] : new[] { "F0F4FB", "ECF5F2", "F4F0FA" }[i]);
        Set("Card", dark ? new[] { "1F2633", "1C2B2C", "282433" }[i] : "FFFFFF"); Set("Ink", dark ? "EFF3FA" : "202B3F"); Set("Sub", dark ? "A9B6CB" : "586980");
        Set("Hover", dark ? "363F50" : "E4ECFA"); Set("Line", dark ? "394456" : "E1E7EF");
        themes.Children.Clear();
        for (int j = 0; j < 3; j++)
        {
            int k = j; var b = Btn("", "", () => { settings.Theme = k; ApplyTheme(); }, names[k]);
            var check = Icon(k == i ? "\uE73E" : "", "Ink", 11); check.Foreground = dark ? Brushes.Black : Brushes.White;
            check.HorizontalAlignment = HorizontalAlignment.Center;
            b.Content = new Border { Child = check, CornerRadius = new(11), Width = 21, Height = 21, Background = (Brush)new BrushConverter().ConvertFromString("#" + accents[k])! };
            b.Padding = new Thickness(5, 4, 5, 4); themes.Children.Add(b);
        }
        var mode = Btn(dark ? "\uE706" : "\uE708", dark ? "浅色" : "深色", () => { settings.Dark = !dark; ApplyTheme(); }, "切换浅色 / 深色");
        mode.Margin = new Thickness(12, 0, 0, 0); themes.Children.Add(mode.Paint("Card")); Caption();
    }
    void Pin()
    {
        var path = active.Location;
        if (!settings.Pins.Remove(path)) settings.Pins.Add(path);
        BuildSide();
    }
    void BuildSide()
    {
        sidebar.Children.Clear();
        void Heading(string text)
        {
            var t = Label(text, "Sub", 12, true); t.Margin = new Thickness(13, 18, 0, 7); sidebar.Children.Add(t);
        }
        void Link(string icon, string name, string path)
        {
            if (path == "") return;
            var b = Btn(icon, name, () => active.Go(path), path);
            var row = (StackPanel)b.Content;
            ((TextBlock)row.Children[0]).Paint("Accent", TextBlock.ForegroundProperty);
            ((TextBlock)row.Children[1]).Margin = new Thickness(13, 0, 0, 0);
            b.HorizontalContentAlignment = HorizontalAlignment.Left; b.Height = 40;
            b.Margin = new Thickness(4, 1, 6, 1); b.Tag = path;
            sidebar.Children.Add(b);
        }
        Heading("快速访问");
        Link("\uE80F", "个人目录", Home);
        Link("\uE7F4", "桌面", Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory));
        Link("\uE896", "下载", Downloads);
        Link("\uE8A5", "文档", Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments));
        Link("\uEB9F", "图片", Environment.GetFolderPath(Environment.SpecialFolder.MyPictures));
        Link("\uE714", "视频", Environment.GetFolderPath(Environment.SpecialFolder.MyVideos));
        if (settings.Pins.Count > 0) Heading("收藏");
        foreach (var path in settings.Pins) Link("\uE734", Short(path), path);
        Heading("驱动器");
        foreach (var d in Environment.GetLogicalDrives()) Link("\uEDA2", "驱动器  " + d[..2], d);
        ActivatePane(active);
    }
    internal void TogglePreview(bool? open = null)
    {
        bool visible = open ?? inspector.Visibility != Visibility.Visible;
        inspector.Visibility = visible ? Visibility.Visible : Visibility.Collapsed;
        if (visible) previewButton.Paint("Tint"); else previewButton.ClearValue(BackgroundProperty);
        UpdatePreview();
    }
    internal void UpdatePreview()
    {
        if (inspector.Visibility == Visibility.Visible) inspector.Display(active.Choice, active.ChoiceCount);
        else inspector.Display(null, 0);
    }
    internal void ActivatePane(Pane pane)
    {
        active = pane; UpdatePreview();
        foreach (var p in panes) p.Paint(p == active ? "Accent" : "Line", Border.BorderBrushProperty);
        foreach (var b in sidebar.Children.OfType<Button>())
        {
            if (string.Equals((string)b.Tag, pane.Location, StringComparison.OrdinalIgnoreCase)) b.Paint("Tint");
            else b.ClearValue(BackgroundProperty);
        }
        if (!busy) status.Text = $"窗格 {panes.IndexOf(active) + 1}    ·    {active.Location}";
    }
    internal void Layout(int count)
    {
        settings.Layout = count = count == 4 ? 4 : count == 1 ? 1 : 2;
        layouts.Children.Clear();
        foreach (var (n, icon, title) in new[] { (1, "\uE739", "单栏"), (2, "\uE8A9", "双栏"), (4, "\uE80A", "四格") })
        {
            var b = Btn(icon, title, () => Layout(n), title, n == count ? "Accent" : "Sub");
            if (n == count) b.Paint("Tint");
            layouts.Children.Add(b);
        }
        area.Children.Clear(); area.ColumnDefinitions.Clear(); area.RowDefinitions.Clear();
        for (int i = 0; i < (count == 4 ? 2 : 1); i++) area.RowDefinitions.Add(new() { MinHeight = 175 });
        for (int i = 0; i < (count > 1 ? 2 : 1); i++) area.ColumnDefinitions.Add(new() { MinWidth = 300 });
        for (int i = 0; i < 4; i++)
        {
            var p = panes[i];
            if (i >= count) { p.Suspend(); continue; }
            Grid.SetRow(p, i / 2); Grid.SetColumn(p, i % 2); area.Children.Add(p); p.Resume();
        }
        if (count > 1)
        {
            var split = new GridSplitter { Width = 6, HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Stretch, Background = Brushes.Transparent, ResizeDirection = GridResizeDirection.Columns, ResizeBehavior = GridResizeBehavior.CurrentAndNext, Margin = new Thickness(0, 0, -3, 0) };
            Grid.SetRowSpan(split, area.RowDefinitions.Count); area.Children.Add(split);
        }
        if (count == 4)
        {
            var split = new GridSplitter { Height = 6, HorizontalAlignment = HorizontalAlignment.Stretch, VerticalAlignment = VerticalAlignment.Bottom, Background = Brushes.Transparent, ResizeDirection = GridResizeDirection.Rows, ResizeBehavior = GridResizeBehavior.CurrentAndNext, Margin = new Thickness(0, 0, 0, -3) };
            Grid.SetColumnSpan(split, 2); area.Children.Add(split);
        }
        ActivatePane(panes.IndexOf(active) < count ? active : panes[0]);
    }
    internal async void Operate(uint action, string[] paths, string? destination)
    {
        if (busy || paths.Length == 0) return;
        if (action == 3 && MessageBox.Show(this, $"确定删除所选的 {paths.Length} 项？\n无法放入回收站时可能永久删除。", "删除确认", MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No) != MessageBoxResult.Yes) return;
        busy = true; status.Text = "正在处理文件…";
        try { await Shell.Run(new WindowInteropHelper(this).Handle, action, paths, destination); }
        catch (Exception e) { Error(e); }
        finally { busy = false; RefreshAll(); }
    }
    internal void RefreshAll() { foreach (var p in panes.Take(settings.Layout)) p.Reload(); ActivatePane(active); }
    void Keys(object sender, KeyEventArgs e)
    {
        var key = e.Key == Key.System ? e.SystemKey : e.Key;
        if (Keyboard.FocusedElement is not TextBox && !active.grid.IsKeyboardFocusWithin &&
            (key is Key.C or Key.X or Key.V or Key.F2 or Key.Delete))
        {
            active.GridKeys(this, e);
            if (e.Handled) return;
        }
        if (Keyboard.Modifiers == ModifierKeys.Control)
        {
            switch (key)
            {
                case Key.D1: active.SetTiles(false); break;
                case Key.D2: active.SetTiles(true); break;
                case Key.T: active.NewTab(active.Location); break;
                case Key.W: active.CloseTab(active.Current); break;
                case Key.L: active.Address(); break;
                case Key.F: active.Find(); break;
                case Key.Tab: active.Next(); break;
                default: return;
            }
        }
        else if (Keyboard.Modifiers == (ModifierKeys.Control | ModifierKeys.Shift) && key == Key.R) active.Batch();
        else if (Keyboard.Modifiers == ModifierKeys.Alt && key == Key.P) TogglePreview();
        else if (key == Key.Escape && inspector.IsVisible && Keyboard.FocusedElement is not TextBox) TogglePreview(false);
        else if (Keyboard.Modifiers == (ModifierKeys.Shift | ModifierKeys.Control) && key == Key.N) active.Edit(true);
        else if (Keyboard.Modifiers == ModifierKeys.Alt && key == Key.Left) active.Travel(false);
        else if (Keyboard.Modifiers == ModifierKeys.Alt && key == Key.Right) active.Travel(true);
        else if (key == Key.F5) active.Reload();
        else return;
        e.Handled = true;
    }
}



