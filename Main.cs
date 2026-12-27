global using System.Windows;
global using System.Windows.Controls;
global using System.Windows.Media;
global using System.Windows.Input;
global using System.IO;
global using static FlowDesk.UI;
using System.Windows.Interop;
using System.Windows.Shell;
using System.Runtime.InteropServices;

namespace FlowDesk;

static class UI
{
    [DllImport("dwmapi.dll")]
    static extern int DwmSetWindowAttribute(IntPtr hwnd, int key, ref int value, int size);
    public static void ApplyWindowChromeNative(Window window, bool dark)
    {
        var h = new WindowInteropHelper(window).Handle;
        if (h == IntPtr.Zero) return;
        int darkMode = dark ? 1 : 0;
        DwmSetWindowAttribute(h, 20, ref darkMode, 4);
        int round = 2;
        DwmSetWindowAttribute(h, 33, ref round, 4);
    }
    public static T ChromeClickable<T>(this T element) where T : IInputElement
    {
        WindowChrome.SetIsHitTestVisibleInChrome(element, true);
        return element;
    }
    public static T Paint<T>(this T c, string color, DependencyProperty? property = null) where T : FrameworkElement
    {
        c.SetResourceReference(property ?? (c is Border ? Border.BackgroundProperty : c is Panel ? Panel.BackgroundProperty : Control.BackgroundProperty), color);
        return c;
    }
    public static TextBlock Label(string s, string color = "Ink", double size = 13, bool bold = false) =>
        new TextBlock { Text = s, FontSize = size, FontWeight = bold ? FontWeights.SemiBold : FontWeights.Normal, VerticalAlignment = VerticalAlignment.Center }
        .Paint(color, TextBlock.ForegroundProperty).Paint(size == 12 ? "SmallText" : size == 13 ? "BodyText" : size == 15 ? "HeadingText" : size == 16 ? "TitleText" : "BrandText", TextBlock.FontSizeProperty);
    public static TextBlock Icon(string code, string color = "Sub", double size = 14)
    {
        var i = Label(code, color, size); i.FontSize = size; i.FontFamily = new FontFamily("Segoe MDL2 Assets"); return i;
    }
    public static Button Btn(string icon, string text, Action click, string tip = "", string color = "Ink", bool bold = false)
    {
        var row = Row();
        if (icon != "") row.Children.Add(Icon(icon, color == "Ink" ? "Sub" : color, 13.5));
        if (text != "")
        {
            var t = Label(text, color, 13, bold); t.Margin = new Thickness(icon == "" ? 0 : 6, 0, 0, 0); row.Children.Add(t);
        }
        var b = new Button { Content = row, ToolTip = tip == "" ? text : tip, VerticalAlignment = VerticalAlignment.Center, MinHeight = 28 };
        b.Click += (_, _) => click();
        return b;
    }
    public static Button PrimaryBtn(string icon, string text, Action click, string tip = "")
    {
        var b = Btn(icon, text, click, tip, "OnAccent", true);
        b.SetResourceReference(FrameworkElement.StyleProperty, "PrimaryButton");
        return b;
    }
    public static StackPanel Row() => new() { Orientation = Orientation.Horizontal };
    public static T Add<T>(this DockPanel p, T item, Dock side = Dock.Top) where T : UIElement
    { DockPanel.SetDock(item, side); p.Children.Add(item); return item; }
    public static Border Box(UIElement child, string color = "Card", int radius = 8, int pad = 0, string? border = null)
    {
        var b = new Border { Child = child, CornerRadius = new(radius), Padding = new(pad), SnapsToDevicePixels = true }.Paint(color);
        if (border != null) { b.BorderThickness = new Thickness(1); b.Paint(border, Border.BorderBrushProperty); }
        return b;
    }
    public static Border InputBox(UIElement child, double padH = 8, double padV = 2)
    {
        var b = new Border { Child = child, Padding = new Thickness(padH, padV, padH, padV), SnapsToDevicePixels = true };
        b.SetResourceReference(FrameworkElement.StyleProperty, "InputShell");
        return b;
    }
    public static Border BrandMark()
    {
        var glyph = new Canvas { Width = 12, Height = 12 };
        glyph.Children.Add(new System.Windows.Shapes.Path { Fill = Brushes.White, Data = Geometry.Parse("M0.5,1.5 Q0.5,0.5 1.5,0.5 L4.8,0.5 L4.8,11.5 L1.5,11.5 Q0.5,11.5 0.5,10.5 Z") });
        glyph.Children.Add(new System.Windows.Shapes.Path { Fill = new SolidColorBrush(Color.FromArgb(190, 255, 255, 255)), Data = Geometry.Parse("M6.5,0.5 L10.5,0.5 Q11.5,0.5 11.5,1.5 L11.5,5.5 L6.5,5.5 Z") });
        glyph.Children.Add(new System.Windows.Shapes.Path { Fill = new SolidColorBrush(Color.FromArgb(120, 255, 255, 255)), Data = Geometry.Parse("M6.5,7 L11.5,7 L11.5,10.5 Q11.5,11.5 10.5,11.5 L6.5,11.5 Z") });
        return new Border { Width = 22, Height = 22, CornerRadius = new(6), Child = glyph, SnapsToDevicePixels = true }.Paint("Accent");
    }
    public static string Home => Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
    public static string Downloads => System.IO.Path.Combine(Home, "Downloads");
    public static string Short(string path) => System.IO.Path.GetFileName(path.TrimEnd('\\')) is { Length: > 0 } s ? s : path;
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
    readonly TextBlock fontValue = Label("", "Muted", 12);
    internal void TextScale(int size)
    {
        settings.TextSize = Math.Clamp(size, 13, 18);
        double value = settings.TextSize;
        var resources = Application.Current.Resources;
        resources["BodyText"] = value; resources["SmallText"] = value - 1; resources["HeadingText"] = value + 2;
        resources["TitleText"] = value + 3; resources["BrandText"] = value + 2;
        FontSize = value; fontValue.Text = value.ToString();
        foreach (var p in panes) p.ResizeText(value);
    }
    internal Settings settings;
    internal List<Pane> panes = new();
    internal Pane active = null!;
    internal readonly Inspector inspector;
    readonly Button previewButton;
    readonly TextBlock maxGlyph = Icon("\uE922", "Sub", 10);
    readonly Border shellRoot;
    readonly Grid area = new();
    readonly StackPanel sidebar = new(), layouts = Row(), themes = Row();
    readonly TextBlock status = Label("就绪", "Muted", 12);
    readonly bool testing;
    bool busy;
    internal MainWindow(bool test)
    {
        testing = test;
        settings = test ? new() : Settings.Load();
        Title = "FlowDesk"; Width = 1280; Height = 800; MinWidth = 980; MinHeight = 560;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        WindowChrome.SetWindowChrome(this, new WindowChrome
        {
            CaptionHeight = 42,
            CornerRadius = new(0),
            GlassFrameThickness = new(0),
            ResizeBorderThickness = new(6),
            UseAeroCaptionButtons = false
        });
        FontFamily = new FontFamily("Segoe UI, Microsoft YaHei UI"); TextScale(settings.TextSize);
        TextOptions.SetTextFormattingMode(this, TextFormattingMode.Display);
        this.Paint("Base"); this.Paint("Ink", ForegroundProperty);

        var outerDock = new DockPanel().Paint("Base");
        shellRoot = new Border { Child = outerDock, BorderThickness = new Thickness(1), SnapsToDevicePixels = true }.Paint("Base").Paint("Line", BorderBrushProperty);
        Content = shellRoot;

        // Minimal Integrated Titlebar (Height 44)
        var titleBarGrid = new DockPanel { Height = 44 };
        var titleBarBorder = new Border { Child = titleBarGrid, BorderThickness = new Thickness(0, 0, 0, 1), SnapsToDevicePixels = true }.Paint("Chrome").Paint("Line", BorderBrushProperty);
        outerDock.Add(titleBarBorder, Dock.Top);

        var brandWrap = new Border { Width = 196, Padding = new Thickness(16, 0, 12, 0) };
        var brand = Row(); brand.VerticalAlignment = VerticalAlignment.Center;
        brand.Children.Add(BrandMark());
        var brandTitle = Label("FlowDesk", "Ink", 13, true); brandTitle.Margin = new Thickness(9, 0, 0, 0);
        brand.Children.Add(brandTitle);
        brandWrap.Child = brand;
        titleBarGrid.Add(brandWrap, Dock.Left);

        var captionControls = Row(); captionControls.VerticalAlignment = VerticalAlignment.Center; captionControls.Margin = new Thickness(4, 0, 6, 0);
        Button CapBtn(UIElement content, Action click, string tip, bool close = false)
        {
            var b = new Button { Content = content, ToolTip = tip }.ChromeClickable();
            b.SetResourceReference(StyleProperty, close ? "CaptionCloseButton" : "CaptionButton");
            b.Click += (_, _) => click();
            return b;
        }
        captionControls.Children.Add(CapBtn(Icon("\uE921", "Sub", 10), () => WindowState = WindowState.Minimized, "最小化"));
        captionControls.Children.Add(CapBtn(maxGlyph, () => WindowState = WindowState == WindowState.Maximized ? WindowState.Normal : WindowState.Maximized, "最大化 / 还原"));
        captionControls.Children.Add(CapBtn(Icon("\uE8BB", "Sub", 10), Close, "关闭", true));
        titleBarGrid.Add(captionControls, Dock.Right);

        var capSep = new Border { Width = 1, Height = 14, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(6, 0, 2, 0) }.Paint("Line");
        titleBarGrid.Add(capSep, Dock.Right);

        // Borderless minimal controls in titlebar
        var rightChrome = Row(); rightChrome.VerticalAlignment = VerticalAlignment.Center;
        var dec = Btn("", "A−", () => TextScale(settings.TextSize - 1), "减小字号", "Sub").ChromeClickable(); dec.Padding = new Thickness(7, 3, 7, 3); dec.MinHeight = 26;
        var inc = Btn("", "A+", () => TextScale(settings.TextSize + 1), "增大字号", "Sub").ChromeClickable(); inc.Padding = new Thickness(7, 3, 7, 3); inc.MinHeight = 26;
        fontValue.MinWidth = 20; fontValue.TextAlignment = TextAlignment.Center;
        rightChrome.Children.Add(dec); rightChrome.Children.Add(fontValue); rightChrome.Children.Add(inc);
        rightChrome.Children.Add(new Border { Width = 1, Height = 12, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(8, 0, 8, 0) }.Paint("Line"));
        themes.VerticalAlignment = VerticalAlignment.Center;
        rightChrome.Children.Add(themes);
        titleBarGrid.Add(rightChrome, Dock.Right);

        layouts.VerticalAlignment = VerticalAlignment.Center; layouts.Margin = new Thickness(8, 0, 0, 0);
        titleBarGrid.Add(layouts, Dock.Left);
        titleBarGrid.Add(new Border());

        // Minimal Bottom Status Bar (Height 26)
        status.TextTrimming = TextTrimming.CharacterEllipsis; status.FontSize = 11.5;
        var statusBar = new Border
        {
            Child = status,
            Height = 26,
            Padding = new Thickness(14, 0, 14, 0),
            BorderThickness = new Thickness(0, 1, 0, 0),
            SnapsToDevicePixels = true
        }.Paint("Chrome").Paint("Line", BorderBrushProperty);
        outerDock.Add(statusBar, Dock.Bottom);

        // Minimalist Sidebar (Width 196)
        var sideContent = new DockPanel { Margin = new Thickness(8, 8, 8, 8) };
        var sideBorder = new Border { Width = 196, Child = sideContent, BorderThickness = new Thickness(0, 0, 1, 0), SnapsToDevicePixels = true }.Paint("Chrome").Paint("Line", BorderBrushProperty);
        outerDock.Add(sideBorder, Dock.Left);
        var pinButton = Btn("\uE728", "收藏当前目录", Pin, "添加或移除当前目录", "Sub");
        pinButton.Height = 32; pinButton.Margin = new Thickness(0, 6, 0, 0); pinButton.HorizontalContentAlignment = HorizontalAlignment.Left;
        sideContent.Add(pinButton, Dock.Bottom);
        sideContent.Add(new ScrollViewer { Content = sidebar, VerticalScrollBarVisibility = ScrollBarVisibility.Auto });

        // Main Workspace
        var workspace = new DockPanel();
        outerDock.Add(workspace);

        var commands = Row();
        var createBtn = PrimaryBtn("\uE8F4", "新建", () => active.Edit(true), "新建文件夹  Ctrl+Shift+N");
        createBtn.Margin = new Thickness(0, 0, 8, 0);
        commands.Children.Add(createBtn);
        commands.Children.Add(Btn("\uE8C6", "剪切", () => active.Copy(true), "Ctrl+X"));
        commands.Children.Add(Btn("\uE8C8", "复制", () => active.Copy(false), "Ctrl+C"));
        commands.Children.Add(Btn("\uE77F", "粘贴", () => active.Paste(), "Ctrl+V"));
        var renBtn = Btn("\uE8AC", "重命名", () => active.Edit(false), "F2"); renBtn.Margin = new Thickness(8, 0, 0, 0);
        commands.Children.Add(renBtn);
        commands.Children.Add(Btn("\uE8D2", "批量重命名", () => active.Batch(), "批量重命名  Ctrl+Shift+R"));
        var delBtn = Btn("\uE74D", "删除", () => active.Delete(), "Delete", "Sub");
        delBtn.SetResourceReference(StyleProperty, "DangerButton"); delBtn.Margin = new Thickness(8, 0, 0, 0);
        commands.Children.Add(delBtn);

        var toolbar = new DockPanel { Margin = new Thickness(12, 6, 12, 4) };
        previewButton = toolbar.Add(Btn("\uE890", "预览", () => TogglePreview(), "文件预览  空格 / Alt+P", "Sub"), Dock.Right);
        previewButton.Margin = new Thickness(4, 0, 0, 0);
        toolbar.Add(Btn("\uE838", "", () => active.Explore(), "在资源管理器中打开", "Sub"), Dock.Right);
        toolbar.Add(new Viewbox { Child = commands, StretchDirection = StretchDirection.DownOnly, HorizontalAlignment = HorizontalAlignment.Left });
        workspace.Add(toolbar, Dock.Top);

        var stage = new DockPanel { Margin = new Thickness(8, 2, 8, 8) };
        workspace.Add(stage);
        inspector = new Inspector(() => TogglePreview(false)) { Visibility = Visibility.Collapsed };
        stage.Add(inspector, Dock.Right);
        stage.Add(area);

        void Fit()
        {
            sideBorder.Visibility = inspector.Visibility == Visibility.Visible && ActualWidth < 1140 ? Visibility.Collapsed : Visibility.Visible;
            brandWrap.Width = sideBorder.Visibility == Visibility.Visible ? 196 : 150;
            inspector.Width = Math.Clamp(ActualWidth * 0.25, 272, 400);
        }
        SizeChanged += (_, _) => Fit(); inspector.IsVisibleChanged += (_, _) => Fit();
        for (int i = 0; i < 4; i++) panes.Add(new Pane(this, i));
        active = panes[0]; TextScale(settings.TextSize);
        ApplyTheme(); BuildSide(); Loaded += (_, _) => Layout(settings.Layout);
        SourceInitialized += (_, _) => ApplyWindowChromeNative(this, settings.Dark);
        StateChanged += (_, _) =>
        {
            Pictures.SetMinimized(WindowState == WindowState.Minimized);
            bool maximized = WindowState == WindowState.Maximized;
            shellRoot.Margin = maximized ? new Thickness(7) : new Thickness(0);
            shellRoot.BorderThickness = maximized ? new Thickness(0) : new Thickness(1);
            maxGlyph.Text = maximized ? "\uE923" : "\uE922";
        };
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
    internal void ApplyTheme()
    {
        int i = settings.Theme = Math.Clamp(settings.Theme, 0, 2);
        bool dark = settings.Dark;
        string[] names = ["海蓝", "松绿", "紫藤"];
        string[] accents = dark ? ["60A5FA", "2DD4BF", "A78BFA"] : ["2563EB", "0D9488", "7C3AED"];
        string[] accentHovers = dark ? ["93C5FD", "5EEAD4", "C4B5FD"] : ["1D4ED8", "0F766E", "6D28D9"];
        string[] tints = dark ? ["1C2738", "162C2B", "241F36"] : ["EEF4FF", "EDF8F6", "F4F0FF"];
        static Color Parse(string hex) => (Color)ColorConverter.ConvertFromString("#" + hex);
        void Set(string key, string hex) => Application.Current.Resources[key] = new SolidColorBrush(Parse(hex));

        Set("Accent", accents[i]);
        Set("AccentHover", accentHovers[i]);
        Set("OnAccent", dark ? "0B0F17" : "FFFFFF");
        Set("Tint", tints[i]);

        // Pure calm neutral surfaces
        Set("Chrome", dark ? "111215" : "F8F9FA");
        Set("Base", dark ? "141519" : "F3F4F6");
        Set("Surface", dark ? "202228" : "F3F4F6");
        Set("Card", dark ? "1A1C21" : "FFFFFF");
        Set("Ink", dark ? "F3F4F6" : "111827");
        Set("Sub", dark ? "9CA3AF" : "6B7280");
        Set("Muted", dark ? "6B7280" : "9CA3AF");
        Set("Hover", dark ? "252830" : "ECEEF2");
        Set("Line", dark ? "262932" : "E5E7EB");
        Set("LineStrong", dark ? "373B47" : "D1D5DB");
        Set("Danger", dark ? "F87171" : "DC2626");
        Set("DangerTint", dark ? "35191F" : "FEE2E2");

        themes.Children.Clear();
        for (int j = 0; j < 3; j++)
        {
            int k = j; var b = Btn("", "", () => { settings.Theme = k; ApplyTheme(); }, names[k]).ChromeClickable();
            var dot = new Border
            {
                CornerRadius = new(7),
                Width = k == i ? 14 : 11,
                Height = k == i ? 14 : 11,
                Background = new SolidColorBrush(Parse(accents[k])),
                Opacity = k == i ? 1 : 0.45
            };
            b.Content = dot; b.Padding = new Thickness(5, 4, 5, 4); b.MinHeight = 26;
            themes.Children.Add(b);
        }
        var mode = Btn(dark ? "\uE706" : "\uE708", "", () => { settings.Dark = !dark; ApplyTheme(); }, dark ? "切换浅色" : "切换深色", "Sub").ChromeClickable();
        mode.Margin = new Thickness(4, 0, 0, 0); mode.Padding = new Thickness(7, 4, 7, 4); mode.MinHeight = 26;
        themes.Children.Add(mode);
        ApplyWindowChromeNative(this, dark);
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
        void Heading(string text, bool first = false)
        {
            var t = Label(text, "Muted", 12); t.FontSize = 11;
            t.Margin = new Thickness(10, first ? 6 : 16, 0, 5);
            sidebar.Children.Add(t);
        }
        void Link(string icon, string name, string path)
        {
            if (path == "") return;
            var dock = new DockPanel();
            var glyph = Icon(icon, "Sub", 14); glyph.Width = 20; glyph.Margin = new Thickness(0, 0, 8, 0);
            var label = Label(name, "Ink", 13); label.TextTrimming = TextTrimming.CharacterEllipsis;
            dock.Add(glyph, Dock.Left); dock.Add(label);
            var b = new Button
            {
                Content = dock,
                ToolTip = path,
                HorizontalContentAlignment = HorizontalAlignment.Stretch,
                Height = 32,
                Padding = new Thickness(9, 4, 8, 4),
                Margin = new Thickness(0, 1, 0, 1),
                Tag = (path, glyph, label)
            };
            b.Click += (_, _) => active.Go(path);
            sidebar.Children.Add(b);
        }
        Heading("快速访问", true);
        Link("\uE80F", "个人目录", Home);
        Link("\uE7F4", "桌面", Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory));
        Link("\uE896", "下载", Downloads);
        Link("\uE8A5", "文档", Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments));
        Link("\uEB9F", "图片", Environment.GetFolderPath(Environment.SpecialFolder.MyPictures));
        Link("\uE714", "视频", Environment.GetFolderPath(Environment.SpecialFolder.MyVideos));
        if (settings.Pins.Count > 0) Heading("收藏");
        foreach (var path in settings.Pins) Link("\uE734", Short(path), path);

        Heading("驱动器");
        var driveTargets = new List<(string Drive, TextBlock Space, Border Fill, Grid Track)>();
        foreach (var d in Environment.GetLogicalDrives())
        {
            var drivePath = d;
            var stack = new StackPanel();
            var topRow = new DockPanel();
            var glyph = Icon("\uEDA2", "Sub", 13.5); glyph.Width = 20; glyph.Margin = new Thickness(0, 0, 8, 0);
            var spaceText = Label("", "Muted", 12); spaceText.FontSize = 11;
            var nameText = Label("磁盘 " + d[..2], "Ink", 13);
            topRow.Add(glyph, Dock.Left); topRow.Add(spaceText, Dock.Right); topRow.Add(nameText);
            stack.Children.Add(topRow);

            var trackGrid = new Grid { Height = 2.5, Margin = new Thickness(28, 5, 2, 1) };
            trackGrid.Children.Add(new Border { CornerRadius = new(1.5) }.Paint("Line"));
            var fillBar = new Border { CornerRadius = new(1.5), HorizontalAlignment = HorizontalAlignment.Left, Width = 0 }.Paint("Muted");
            trackGrid.Children.Add(fillBar);
            stack.Children.Add(trackGrid);

            var b = new Button
            {
                Content = stack,
                ToolTip = drivePath,
                HorizontalContentAlignment = HorizontalAlignment.Stretch,
                Padding = new Thickness(9, 5, 8, 5),
                Margin = new Thickness(0, 1, 0, 1),
                Tag = (drivePath, glyph, nameText)
            };
            b.Click += (_, _) => active.Go(drivePath);
            sidebar.Children.Add(b);
            driveTargets.Add((drivePath, spaceText, fillBar, trackGrid));
        }
        _ = Task.Run(() =>
        {
            var stats = new List<(string Drive, double Ratio, string FreeText)>();
            foreach (var item in driveTargets)
            {
                try
                {
                    var di = new DriveInfo(item.Drive);
                    if (di.IsReady && di.TotalSize > 0)
                    {
                        double ratio = 1.0 - (double)di.AvailableFreeSpace / di.TotalSize;
                        stats.Add((item.Drive, Math.Clamp(ratio, 0.02, 1.0), Entry.Format(di.AvailableFreeSpace)));
                    }
                }
                catch { }
            }
            Dispatcher.InvokeAsync(() =>
            {
                foreach (var (drv, ratio, freeText) in stats)
                {
                    var match = driveTargets.FirstOrDefault(x => x.Drive == drv);
                    if (match.Space == null) continue;
                    match.Space.Text = freeText;
                    void ApplyWidth()
                    {
                        double w = match.Track.ActualWidth > 0 ? match.Track.ActualWidth : 130;
                        match.Fill.Width = Math.Max(3, w * ratio);
                    }
                    if (ratio > 0.88) match.Fill.Paint("Danger");
                    match.Track.SizeChanged += (_, _) => ApplyWidth();
                    ApplyWidth();
                }
            });
        });
        ActivatePane(active);
    }
    internal void TogglePreview(bool? open = null)
    {
        bool visible = open ?? inspector.Visibility != Visibility.Visible;
        inspector.Visibility = visible ? Visibility.Visible : Visibility.Collapsed;
        if (visible) previewButton.Paint("Tint"); else previewButton.ClearValue(BackgroundProperty);
        if (previewButton.Content is StackPanel sp)
        {
            if (sp.Children[0] is TextBlock ic) ic.Paint(visible ? "Accent" : "Sub", TextBlock.ForegroundProperty);
            if (sp.Children.Count > 1 && sp.Children[1] is TextBlock lb) lb.Paint(visible ? "Accent" : "Sub", TextBlock.ForegroundProperty);
        }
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
        foreach (var p in panes) p.SetActiveVisual(p == active);
        foreach (var b in sidebar.Children.OfType<Button>())
        {
            if (b.Tag is not (string path, TextBlock glyph, TextBlock label)) continue;
            bool match = string.Equals(path, pane.Location, StringComparison.OrdinalIgnoreCase);
            glyph.Paint(match ? "Accent" : "Sub", TextBlock.ForegroundProperty);
            label.FontWeight = match ? FontWeights.SemiBold : FontWeights.Normal;
            if (match) b.Paint("Tint"); else b.ClearValue(BackgroundProperty);
        }
        if (!busy) status.Text = $"窗格 {panes.IndexOf(active) + 1}  ·  {active.Location}";
    }
    internal void Layout(int count)
    {
        settings.Layout = count = count == 4 ? 4 : count == 1 ? 1 : 2;
        layouts.Children.Clear();
        foreach (var (n, icon, title) in new[] { (1, "\uE739", "单栏"), (2, "\uE8A9", "双栏"), (4, "\uE80A", "四格") })
        {
            bool current = n == count;
            var b = Btn(icon, title, () => Layout(n), title, current ? "Ink" : "Sub", current).ChromeClickable();
            b.MinHeight = 26; b.Padding = new Thickness(9, 3, 9, 3); b.Margin = new Thickness(0, 0, 2, 0);
            if (current) b.Paint("Hover");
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
            var split = new GridSplitter { Width = 8, HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Stretch, Background = Brushes.Transparent, ResizeDirection = GridResizeDirection.Columns, ResizeBehavior = GridResizeBehavior.CurrentAndNext, Margin = new Thickness(0, 0, -4, 0) };
            Grid.SetRowSpan(split, area.RowDefinitions.Count); area.Children.Add(split);
        }
        if (count == 4)
        {
            var split = new GridSplitter { Height = 8, HorizontalAlignment = HorizontalAlignment.Stretch, VerticalAlignment = VerticalAlignment.Bottom, Background = Brushes.Transparent, ResizeDirection = GridResizeDirection.Rows, ResizeBehavior = GridResizeBehavior.CurrentAndNext, Margin = new Thickness(0, 0, 0, -4) };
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
