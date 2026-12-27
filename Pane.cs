using System.Diagnostics;
using System.Windows.Data;
using System.Windows.Threading;

namespace FlowDesk;

class Pane : Border
{
    class Tab(string path)
    {
        public string Path = path;
        public Stack<string> Back = new(), Forward = new();
        public string Query = "";
        public int Sort;
        public bool Desc;
    }
    readonly MainWindow host;
    readonly List<Tab> tabs = [];
    internal int Current { get; private set; }
    Tab Selected => tabs[Current];
    public string Location => Selected.Path;
    public string[] Paths => tabs.Select(t => t.Path).ToArray();
    readonly TextBox address = new(), filter = new();
    readonly StackPanel crumbs = Row();
    readonly ScrollViewer crumbScroll = new() { HorizontalScrollBarVisibility = ScrollBarVisibility.Hidden, VerticalScrollBarVisibility = ScrollBarVisibility.Disabled };
    readonly DockPanel crumbHost = new();
    readonly Border activeDot = new() { Width = 6, Height = 6, CornerRadius = new(3), VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 7, 0) };
    readonly TextBlock info = Label("", "Muted", 12), empty = Label("", "Muted");
    readonly StackPanel strip = Row();
    readonly ScrollViewer scroll = new() { HorizontalScrollBarVisibility = ScrollBarVisibility.Hidden, VerticalScrollBarVisibility = ScrollBarVisibility.Disabled };
    internal readonly DataGrid grid = new()
    {
        AutoGenerateColumns = false,
        IsReadOnly = true,
        EnableRowVirtualization = true,
        GridLinesVisibility = DataGridGridLinesVisibility.None,
        HeadersVisibility = DataGridHeadersVisibility.Column,
        BorderThickness = new(0),
        RowHeight = 35,
        CanUserReorderColumns = false,
        CanUserResizeRows = false,
        CanUserAddRows = false,
        CanUserDeleteRows = false,
        CanUserResizeColumns = false,
        SelectionMode = DataGridSelectionMode.Extended,
        SelectionUnit = DataGridSelectionUnit.FullRow,
        HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled
    };
    readonly Button back, forward, listButton, tileButton;
    internal readonly ListBox gallery = new() { SelectionMode = SelectionMode.Extended, BorderThickness = new(0), Padding = new Thickness(6, 6, 6, 6) };
    internal bool Tiles { get; private set; }
    bool isActivePane;
    System.Collections.IList Choices => Tiles ? gallery.SelectedItems : grid.SelectedItems;
    internal Entry? Choice => (Tiles ? gallery.SelectedItem : grid.SelectedItem) as Entry;
    internal int ChoiceCount => Choices.Count;
    internal void SetActiveVisual(bool isActive)
    {
        isActivePane = isActive;
        this.Paint(isActive ? "LineStrong" : "Line", BorderBrushProperty);
        activeDot.Paint(isActive ? "Accent" : "LineStrong");
        activeDot.Opacity = isActive ? 1 : 0.45;
    }
    internal void SetTiles(bool tiles)
    {
        if (Tiles == tiles && gallery.Visibility == (tiles ? Visibility.Visible : Visibility.Collapsed)) return;
        var chosen = Choices.Cast<Entry>().ToArray();
        Tiles = tiles;
        grid.Visibility = tiles ? Visibility.Collapsed : Visibility.Visible;
        gallery.Visibility = tiles ? Visibility.Visible : Visibility.Collapsed;
        if (tiles) { grid.UnselectAll(); gallery.ItemsSource = grid.ItemsSource; }
        else gallery.ItemsSource = null;
        void StyleView(Button b, bool on)
        {
            if (on) b.Paint("Surface"); else b.ClearValue(BackgroundProperty);
            if (b.Content is StackPanel sp && sp.Children.Count > 0 && sp.Children[0] is TextBlock ic)
                ic.Paint(on ? "Ink" : "Muted", TextBlock.ForegroundProperty);
        }
        StyleView(tileButton, tiles);
        StyleView(listButton, !tiles);
        if (chosen.Length > 0 && chosen.Length == grid.Items.Count) { if (tiles) gallery.SelectAll(); else grid.SelectAll(); }
        else foreach (var item in chosen) Choices.Add(item);
        if (chosen.Length > 0) { if (tiles) gallery.ScrollIntoView(chosen[0]); else grid.ScrollIntoView(chosen[0]); }
        Count();
    }
    bool running;
    List<Entry>? source;
    CancellationTokenSource? reading, sorting;
    FileSystemWatcher? watcher;
    readonly DispatcherTimer debounce = new() { Interval = TimeSpan.FromMilliseconds(380) };
    Point? drag;
    internal void ResizeText(double size)
    {
        grid.RowHeight = size + 20;
        grid.Columns[1].Width = 10.5 * size + 16;
        grid.Columns[2].Width = 5.6 * size + 14;
        UpdateColumns();
    }
    void UpdateColumns() => grid.Columns[1].Visibility = grid.ActualWidth < 200 + 17 * host.settings.TextSize ? Visibility.Collapsed : Visibility.Visible;
    void SetAddressMode(bool editing)
    {
        address.Visibility = editing ? Visibility.Visible : Visibility.Collapsed;
        crumbHost.Visibility = editing ? Visibility.Collapsed : Visibility.Visible;
        if (editing)
        {
            address.Text = Location;
            address.Focus();
            address.SelectAll();
        }
    }
    void BuildCrumbs()
    {
        crumbs.Children.Clear();
        string loc = Location;
        var parts = new List<(string Name, string Target)>();
        try
        {
            if (loc.StartsWith(@"\\"))
            {
                var trimmed = loc.TrimStart('\\').Split('\\', StringSplitOptions.RemoveEmptyEntries);
                if (trimmed.Length >= 2)
                {
                    string acc = @"\\" + trimmed[0] + @"\" + trimmed[1];
                    parts.Add((acc, acc));
                    for (int i = 2; i < trimmed.Length; i++) { acc = Path.Combine(acc, trimmed[i]); parts.Add((trimmed[i], acc)); }
                }
                else parts.Add((loc, loc));
            }
            else
            {
                string root = Path.GetPathRoot(loc) ?? "";
                if (root != "") parts.Add((root.TrimEnd('\\'), root));
                string rest = loc.Length > root.Length ? loc[root.Length..] : "";
                string acc = root;
                foreach (var seg in rest.Split('\\', StringSplitOptions.RemoveEmptyEntries))
                {
                    acc = Path.Combine(acc, seg);
                    parts.Add((seg, acc));
                }
            }
        }
        catch { parts.Add((loc, loc)); }
        if (parts.Count == 0) parts.Add((loc, loc));

        bool compact = parts.Count > 4;
        var shown = compact ? new List<(string Name, string Target, bool Ellipsis)> { (parts[0].Name, parts[0].Target, false), ("…", "", true) } : new();
        if (compact)
        {
            for (int i = parts.Count - 3; i < parts.Count; i++) shown.Add((parts[i].Name, parts[i].Target, false));
        }
        else
        {
            foreach (var p in parts) shown.Add((p.Name, p.Target, false));
        }

        for (int i = 0; i < shown.Count; i++)
        {
            bool last = i == shown.Count - 1;
            var item = shown[i];
            if (i > 0)
            {
                var sep = Label("/", "Muted", 12);
                sep.Margin = new Thickness(1, 0, 1, 0); sep.Opacity = 0.6;
                crumbs.Children.Add(sep);
            }
            var label = Label(item.Name, last ? "Ink" : "Sub", 12, last);
            label.MaxWidth = last ? 180 : 115;
            label.TextTrimming = TextTrimming.CharacterEllipsis;
            var btn = new Button { Content = label, ToolTip = item.Ellipsis ? loc : item.Target };
            btn.SetResourceReference(StyleProperty, "CrumbButton");
            if (item.Ellipsis) btn.Click += (_, _) => SetAddressMode(true);
            else { string target = item.Target; btn.Click += (_, _) => Go(target); }
            crumbs.Children.Add(btn);
        }
        Dispatcher.InvokeAsync(() => crumbScroll.ScrollToRightEnd(), DispatcherPriority.Loaded);
    }
    internal Pane(MainWindow window, int index)
    {
        host = window;
        var s = host.settings;
        if (index < s.Tabs.Count) foreach (var path in s.Tabs[index]) tabs.Add(new(path));
        if (tabs.Count == 0) tabs.Add(new(@"C:\"));
        Current = Math.Clamp(s.Selected.ElementAtOrDefault(index), 0, tabs.Count - 1);
        CornerRadius = new(10); Margin = new(4); BorderThickness = new(1); SnapsToDevicePixels = true; this.Paint("Card").Paint("Line", BorderBrushProperty);
        PreviewMouseDown += (_, _) => host.ActivatePane(this);
        GotKeyboardFocus += (_, _) => { if (host.active != this) host.ActivatePane(this); };

        var body = new DockPanel(); Child = body;

        // Clean unified top area (no heavy colored band)
        var headerStack = new StackPanel { Margin = new Thickness(10, 8, 10, 6) };
        body.Add(headerStack, Dock.Top);

        var tabBar = new DockPanel();
        var newTab = Btn("\uE710", "", () => NewTab(Location), "新建标签页  Ctrl+T", "Muted");
        newTab.Padding = new Thickness(6, 4, 6, 4); newTab.MinHeight = 26;
        tabBar.Add(newTab, Dock.Right);
        tileButton = Btn("\uE80A", "", () => SetTiles(true), "缩略图  Ctrl+2", "Muted");
        listButton = Btn("\uE8FD", "", () => SetTiles(false), "详细列表  Ctrl+1", "Muted");
        listButton.Padding = tileButton.Padding = new Thickness(6, 4, 6, 4);
        listButton.MinHeight = tileButton.MinHeight = 26;
        tabBar.Add(tileButton, Dock.Right);
        tabBar.Add(listButton, Dock.Right);
        scroll.Content = strip; tabBar.Add(scroll);
        scroll.PreviewMouseWheel += (_, e) => { scroll.ScrollToHorizontalOffset(scroll.HorizontalOffset - e.Delta); e.Handled = true; };
        headerStack.Children.Add(tabBar);

        var nav = new DockPanel { Margin = new Thickness(0, 6, 0, 0) };
        Button NavBtn(string icon, Action click, string tip)
        {
            var b = Btn(icon, "", click, tip, "Sub");
            b.Padding = new Thickness(6, 4, 6, 4); b.MinHeight = 28;
            return b;
        }
        back = nav.Add(NavBtn("\uE72B", () => Travel(false), "后退  Alt+←"), Dock.Left);
        forward = nav.Add(NavBtn("\uE72A", () => Travel(true), "前进  Alt+→"), Dock.Left);
        var upBtn = nav.Add(NavBtn("\uE74A", Up, "上一级  Backspace"), Dock.Left); upBtn.Margin = new Thickness(0, 0, 6, 0);
        var refreshBtn = nav.Add(NavBtn("\uE72C", Reload, "刷新  F5"), Dock.Right); refreshBtn.Margin = new Thickness(6, 0, 0, 0);

        address.ToolTip = "输入路径并按 Enter  ·  Ctrl+L";
        address.Height = 26; address.Visibility = Visibility.Collapsed;
        address.KeyDown += (_, e) =>
        {
            if (e.Key == Key.Enter) { Go(address.Text); SetAddressMode(false); (Tiles ? (Control)gallery : grid).Focus(); e.Handled = true; }
            if (e.Key == Key.Escape) { SetAddressMode(false); (Tiles ? (Control)gallery : grid).Focus(); e.Handled = true; }
        };
        address.LostKeyboardFocus += (_, _) => SetAddressMode(false);

        crumbScroll.Content = crumbs;
        var clickBlank = new Border { Background = Brushes.Transparent, Cursor = Cursors.IBeam, ToolTip = "点击编辑路径  ·  Ctrl+L" };
        clickBlank.MouseLeftButtonDown += (_, _) => SetAddressMode(true);
        crumbHost.Add(crumbScroll, Dock.Left);
        crumbHost.Add(clickBlank);

        var pathSlot = new Grid { Height = 26 };
        pathSlot.Children.Add(crumbHost);
        pathSlot.Children.Add(address);
        nav.Add(InputBox(pathSlot, 6, 1));
        headerStack.Children.Add(nav);

        // Minimal hairline footer
        var footerDock = new DockPanel { Height = 28 };
        var search = new DockPanel { Width = 152 };
        var searchIcon = Icon("\uE721", "Muted", 11.5); searchIcon.Margin = new Thickness(1, 0, 4, 0);
        search.Add(searchIcon, Dock.Left);
        var input = search.Add(new Grid());
        var hint = Label("筛选", "Muted", 12); hint.IsHitTestVisible = false; hint.Margin = new Thickness(4, 0, 0, 0);
        filter.Height = 22;
        input.Children.Add(hint); input.Children.Add(filter);
        var searchBox = InputBox(search, 6, 1); searchBox.VerticalAlignment = VerticalAlignment.Center;
        footerDock.Add(searchBox, Dock.Right);
        footerDock.Add(info);
        var footerBorder = new Border
        {
            Child = footerDock,
            BorderThickness = new Thickness(0, 1, 0, 0),
            Padding = new Thickness(12, 5, 10, 5),
            SnapsToDevicePixels = true
        }.Paint("Line", BorderBrushProperty);
        body.Add(footerBorder, Dock.Bottom);
        filter.TextChanged += (_, _) =>
        {
            Selected.Query = filter.Text; hint.Visibility = filter.Text == "" ? Visibility.Visible : Visibility.Hidden;
            if (source != null) Show(true);
        };
        filter.KeyDown += (_, e) => { if (e.Key == Key.Escape) { filter.Clear(); (Tiles ? (Control)gallery : grid).Focus(); } };

        var center = body.Add(new Grid()); center.Children.Add(grid.Paint("Card"));
        gallery.ItemsPanel = (ItemsPanelTemplate)FindResource("Tiles");
        gallery.ItemContainerStyle = (Style)FindResource("TileStyle");
        ScrollViewer.SetHorizontalScrollBarVisibility(gallery, ScrollBarVisibility.Disabled);
        ScrollViewer.SetVerticalScrollBarVisibility(gallery, ScrollBarVisibility.Auto);
        ScrollViewer.SetCanContentScroll(gallery, true);
        center.Children.Add(gallery.Paint("Card"));
        SetTiles(s.Gallery.ElementAtOrDefault(index));
        empty.HorizontalAlignment = HorizontalAlignment.Center; empty.IsHitTestVisible = false; empty.TextWrapping = TextWrapping.Wrap;
        empty.Margin = new Thickness(20, 44, 20, 0); center.Children.Add(empty);
        VirtualizingPanel.SetIsVirtualizing(grid, true); VirtualizingPanel.SetVirtualizationMode(grid, VirtualizationMode.Recycling);
        grid.Columns.Add(new DataGridTemplateColumn { CellTemplate = (DataTemplate)FindResource("NameCell"), Width = new DataGridLength(1, DataGridLengthUnitType.Star), MinWidth = 100, CanUserSort = true, SortMemberPath = "Name" });
        grid.Columns.Add(new DataGridTextColumn { Binding = new Binding("Modified") { StringFormat = "yyyy-MM-dd HH:mm" }, ElementStyle = (Style)FindResource("MutedCell"), Width = 148 });
        var sizeHeader = new Style(typeof(System.Windows.Controls.Primitives.DataGridColumnHeader), (Style)FindResource(typeof(System.Windows.Controls.Primitives.DataGridColumnHeader)));
        sizeHeader.Setters.Add(new Setter(Control.HorizontalContentAlignmentProperty, HorizontalAlignment.Right));
        grid.Columns.Add(new DataGridTextColumn { Binding = new Binding("Size"), ElementStyle = (Style)FindResource("SizeCell"), HeaderStyle = sizeHeader, Width = 88 });
        grid.SizeChanged += (_, _) => UpdateColumns();
        grid.Sorting += (_, e) =>
        {
            e.Handled = true; int column = e.Column.DisplayIndex;
            Selected.Desc = Selected.Sort == column && !Selected.Desc; Selected.Sort = column;
            Show();
        };
        Connect(grid); Connect(gallery);
        debounce.Tick += (_, _) => { debounce.Stop(); Reload(); };
    }
    void Connect(Control control)
    {
        var view = (System.Windows.Controls.Primitives.Selector)control;
        view.SelectionChanged += (_, _) => Count();
        view.PreviewKeyDown += GridKeys;
        view.MouseDoubleClick += (_, e) => { if (RowAt(e.OriginalSource) != null) Open(); };
        view.PreviewMouseRightButtonDown += (_, e) =>
        {
            if (RowAt(e.OriginalSource) is Entry r) { if (!Choices.Contains(r)) view.SelectedItem = r; }
            else Choices.Clear();
        };
        view.ContextMenu = new ContextMenu();
        void Item(string title, Action a)
        {
            var m = new MenuItem { Header = title }; m.Click += (_, _) => a(); view.ContextMenu.Items.Add(m);
        }
        void Sep() => view.ContextMenu.Items.Add(new Separator());
        Item("打开", Open); Item("在新标签页打开", () => { if (Choice is Entry { Folder: true } f) NewTab(f.Path); });
        Item("预览", () => host.TogglePreview(true));
        Sep();
        Item("剪切", () => Copy(true)); Item("复制", () => Copy(false)); Item("粘贴", Paste);
        Item("复制路径", () => { if (PathsSelected.Length > 0) try { Clipboard.SetText(string.Join(Environment.NewLine, PathsSelected)); } catch (Exception e) { Error(e); } });
        Sep();
        Item("新建文件夹", () => Edit(true)); Item("重命名", () => Edit(false)); Item("批量重命名", Batch); Item("删除", Delete);
        Sep();
        Item("在资源管理器中打开", Explore);
        view.PreviewMouseLeftButtonDown += (_, e) => drag = RowAt(e.OriginalSource) != null ? e.GetPosition(view) : null;
        view.PreviewMouseMove += (_, e) =>
        {
            if (drag is not Point start || e.LeftButton != MouseButtonState.Pressed || (start - e.GetPosition(view)).Length < 7) return;
            drag = null;
            if (PathsSelected.Length > 0) DragDrop.DoDragDrop(view, new DataObject(DataFormats.FileDrop, PathsSelected), DragDropEffects.Copy | DragDropEffects.Move);
        };
        view.AllowDrop = true;
        view.PreviewDragOver += (_, e) =>
        {
            e.Effects = e.Data.GetDataPresent(DataFormats.FileDrop) ? e.AllowedEffects & ((e.KeyStates & DragDropKeyStates.ShiftKey) != 0 ? DragDropEffects.Move : DragDropEffects.Copy) : DragDropEffects.None; e.Handled = true;
        };
        view.PreviewDrop += (_, e) =>
        {
            e.Handled = true;
            if (e.Data.GetData(DataFormats.FileDrop) is not string[] files) return;
            string target = RowAt(e.OriginalSource) is Entry { Folder: true } dir ? dir.Path : Location;
            bool move = (e.KeyStates & DragDropKeyStates.ShiftKey) != 0;
            e.Effects = DragDropEffects.None;
            if (files.Any(f => string.Equals(f, target, StringComparison.OrdinalIgnoreCase))) return;
            host.Operate(move ? 1u : 2u, files, target);
        };
    }
    Entry? RowAt(object obj) => obj is DependencyObject d ? (ItemsControl.ContainerFromElement(Tiles ? (ItemsControl)gallery : grid, d) as FrameworkElement)?.DataContext as Entry : null;
    void Tabs()
    {
        if (activeDot.Parent is Panel prevParent) prevParent.Children.Remove(activeDot);
        strip.Children.Clear();
        for (int i = 0; i < tabs.Count; i++)
        {
            int k = i; bool active = i == Current;
            var dock = new DockPanel();
            if (tabs.Count > 1)
            {
                var close = Btn("\uE711", "", () => CloseTab(k), "关闭标签  Ctrl+W", "Muted");
                close.Padding = new Thickness(4, 2, 6, 2); close.MinHeight = 22;
                if (close.Content is StackPanel csp && csp.Children.Count > 0 && csp.Children[0] is TextBlock x) x.FontSize = 9.5;
                dock.Add(close, Dock.Right);
            }
            var tabContent = new DockPanel();
            if (active) tabContent.Add(activeDot, Dock.Left);
            var text = Label(Short(tabs[i].Path), active ? "Ink" : "Sub", 12, active);
            text.TextTrimming = TextTrimming.CharacterEllipsis;
            tabContent.Add(text);
            var b = new Button
            {
                Content = tabContent,
                ToolTip = tabs[i].Path,
                Padding = new Thickness(9, 4, tabs.Count > 1 ? 4 : 10, 4),
                MinHeight = 26,
                HorizontalContentAlignment = HorizontalAlignment.Stretch
            };
            b.Click += (_, _) => Switch(k);
            dock.Add(b);
            var box = Box(dock, "Surface", 6, 0);
            if (!active) box.Background = Brushes.Transparent;
            box.MaxWidth = 172; box.Margin = new Thickness(0, 0, 4, 0);
            strip.Children.Add(box);
            if (active) box.Loaded += (_, _) => box.BringIntoView();
        }
        SetActiveVisual(isActivePane);
        back.IsEnabled = Selected.Back.Count > 0; forward.IsEnabled = Selected.Forward.Count > 0;
        address.Text = Location;
        BuildCrumbs();
        if (host.active == this) host.ActivatePane(this);
    }
    void Switch(int i) { Current = i; Reload(); }
    public void Next() => Switch((Current + 1) % tabs.Count);
    public void NewTab(string path) { tabs.Add(new(path)); Switch(tabs.Count - 1); }
    public void CloseTab(int i)
    {
        if (tabs.Count <= 1) return;
        tabs.RemoveAt(i); Switch(Math.Min(i < Current ? Current - 1 : Current, tabs.Count - 1));
    }
    public void Address() => SetAddressMode(true);
    public void Find() { filter.Focus(); filter.SelectAll(); }
    void Up() { if (Directory.GetParent(Location) is { } p) Go(p.FullName); }
    public void Go(string path)
    {
        try
        {
            path = Path.TrimEndingDirectorySeparator(Path.GetFullPath(Environment.ExpandEnvironmentVariables(path.Trim().Trim('"')), Location));
            if (path != Location) { Selected.Back.Push(Location); Selected.Forward.Clear(); Selected.Path = path; Selected.Query = ""; }
            Reload();
        }
        catch (Exception e) { Error(e); }
    }
    public void Travel(bool ahead)
    {
        var t = Selected;
        if ((ahead ? t.Forward : t.Back).TryPop(out var path))
        {
            (ahead ? t.Back : t.Forward).Push(Location); t.Path = path; t.Query = ""; Reload();
        }
    }
    public void Resume() { if (!running) { running = true; Reload(); } }
    public void Suspend()
    {
        running = false; reading?.Cancel(); sorting?.Cancel(); debounce.Stop(); watcher?.Dispose(); watcher = null;
        source = null; gallery.ItemsSource = null; grid.ItemsSource = null;
    }
    void Watch(string path)
    {
        try
        {
            watcher = new FileSystemWatcher(path) { NotifyFilter = NotifyFilters.FileName | NotifyFilters.DirectoryName | NotifyFilters.LastWrite | NotifyFilters.Size };
            void Changed(object sender, EventArgs e)
            {
                if (Interlocked.Exchange(ref pending, 1) != 0) return;
                Dispatcher.InvokeAsync(() => { Interlocked.Exchange(ref pending, 0); if (running) { debounce.Stop(); debounce.Start(); } });
            }
            watcher.Created += Changed; watcher.Deleted += Changed; watcher.Renamed += Changed; watcher.Changed += Changed; watcher.Error += Changed;
            watcher.EnableRaisingEvents = true;
        }
        catch (Exception) { watcher?.Dispose(); watcher = null; }
    }
    int pending;
    public async void Reload()
    {
        if (!running) return;
        Suspend(); running = true;
        Tabs(); filter.Text = Selected.Query;
        empty.Text = "正在读取…"; info.Text = "加载中";
        reading = new(); var token = reading.Token; string path = Location;
        try
        {
            var data = await Task.Run(() => Entry.Read(path, token), token);
            if (token.IsCancellationRequested) return;
            source = data; Show(); if (!path.StartsWith(@"\\") && !token.IsCancellationRequested) Watch(path);
        }
        catch (OperationCanceledException) { }
        catch (Exception e) { if (!token.IsCancellationRequested) { empty.Text = e.Message; info.Text = "读取失败"; } }
    }
    async void Show(bool delay = false)
    {
        if (source == null) return;
        sorting?.Cancel(); sorting = new(); var token = sorting.Token;
        var data = source; var t = Selected; var query = t.Query; int sort = t.Sort; bool desc = t.Desc;
        for (int i = 0; i < 3; i++) grid.Columns[i].Header = new[] { "名称", "修改时间", "大小" }[i] + (i == sort ? desc ? "  ↓" : "  ↑" : "");
        try
        {
            if (delay) await Task.Delay(140, token);
            var list = await Task.Run(() => Entry.View(data, query, sort, desc, token), token);
            if (token.IsCancellationRequested) return;
            grid.ItemsSource = list; if (Tiles) gallery.ItemsSource = list; empty.Text = list.Length > 0 ? "" : query == "" ? "此文件夹为空" : "没有匹配的文件";
            Count();
        }
        catch (OperationCanceledException) { }
    }
    void Count() { if (host.active == this) host.UpdatePreview(); info.Text = Choices.Count > 0 ? $"已选 {Choices.Count} / {grid.Items.Count}" : $"{grid.Items.Count:N0} 项"; }
    string[] PathsSelected => Choices.Cast<Entry>().Select(i => i.Path).ToArray();
    static void Launch(string path) { try { Process.Start(new ProcessStartInfo(path) { UseShellExecute = true }); } catch (Exception e) { Error(e); } }
    public void Explore() => Launch(Location);
    void Open() { if (Choice is Entry f) { if (f.Folder) Go(f.Path); else Launch(f.Path); } }
    public void Delete() => host.Operate(3, PathsSelected, null);
    public void Copy(bool cut)
    {
        var paths = PathsSelected; if (paths.Length == 0) return;
        try
        {
            var data = new DataObject(); data.SetData(DataFormats.FileDrop, paths);
            data.SetData("Preferred DropEffect", new MemoryStream(BitConverter.GetBytes(cut ? 2 : 1)));
            Clipboard.SetDataObject(data, true);
        }
        catch (Exception e) { Error(e); }
    }
    public void Paste()
    {
        try
        {
            var paths = Clipboard.GetFileDropList().Cast<string>().ToArray();
            bool move = Clipboard.GetData("Preferred DropEffect") is MemoryStream ms && ms.ToArray().FirstOrDefault() == 2;
            host.Operate(move ? 1u : 2u, paths, Location);
        }
        catch (Exception e) { Error(e); }
    }
    public void Batch()
    {
        if (ChoiceCount == 0) { MessageBox.Show(host, "请先选择需要重命名的文件或文件夹。", "批量重命名"); return; }
        var selected = Choices.Cast<Entry>().ToHashSet();
        var ordered = grid.Items.Cast<Entry>().Where(selected.Contains).ToArray();
        var dialog = new RenameWindow(host, ordered);
        if (dialog.ShowDialog() == true) host.RefreshAll();
    }
    public void Edit(bool create)
    {
        if (!create && ChoiceCount > 1) { Batch(); return; }
        var file = Choice;
        if (!create && (file == null || Choices.Count != 1)) return;
        string path = Location;
        var dialog = new Window
        {
            Owner = host,
            Title = create ? "新建文件夹" : "重命名",
            Width = 390,
            SizeToContent = SizeToContent.Height,
            ResizeMode = ResizeMode.NoResize,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            ShowInTaskbar = false,
            FontFamily = host.FontFamily
        };
        dialog.SourceInitialized += (_, _) => ApplyWindowChromeNative(dialog, host.settings.Dark);
        var stack = new StackPanel { Margin = new Thickness(20, 18, 20, 18) }; dialog.Content = stack; dialog.Paint("Card");
        var field = new TextBox { Text = create ? "新建文件夹" : file!.Name, Height = 32 };
        var fieldBox = InputBox(field, 8, 2); fieldBox.BorderBrush = (Brush)Application.Current.Resources["Line"];
        stack.Children.Add(fieldBox);
        var controls = Row(); controls.HorizontalAlignment = HorizontalAlignment.Right; controls.Margin = new Thickness(0, 16, 0, 0); stack.Children.Add(controls);
        var cancel = Btn("", "取消", () => dialog.DialogResult = false, "", "Sub"); cancel.IsCancel = true; cancel.Margin = new Thickness(0, 0, 8, 0); controls.Children.Add(cancel);
        var ok = PrimaryBtn("", "确定", () => dialog.DialogResult = true); ok.IsDefault = true; controls.Children.Add(ok);
        field.Focus(); field.Select(0, !create && !file!.Folder ? Path.GetFileNameWithoutExtension(file.Name).Length : field.Text.Length);
        if (dialog.ShowDialog() != true) return;
        try
        {
            string name = field.Text;
            if (string.IsNullOrWhiteSpace(name) || name.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 || name.EndsWith('.') || name.EndsWith(' ')) throw new IOException("名称无效");
            var dest = Path.Combine(path, name);
            if (create)
            {
                if (!Directory.Exists(path)) throw new IOException("当前路径不可用"); if (Directory.Exists(dest)) throw new IOException("文件夹已存在");
                Directory.CreateDirectory(dest);
            }
            else if (file!.Folder) Directory.Move(file.Path, dest);
            else File.Move(file.Path, dest);
            host.RefreshAll();
        }
        catch (Exception e) { Error(e); }
    }
    internal void GridKeys(object sender, KeyEventArgs e)
    {
        if (Keyboard.Modifiers == ModifierKeys.Control)
        {
            switch (e.Key) { case Key.C: Copy(false); break; case Key.X: Copy(true); break; case Key.V: Paste(); break; default: return; }
        }
        else if (Keyboard.Modifiers == ModifierKeys.None)
        {
            switch (e.Key) { case Key.Space: host.TogglePreview(); break; case Key.Enter: Open(); break; case Key.Back: Up(); break; case Key.F2: Edit(false); break; case Key.Delete: Delete(); break; default: return; }
        }
        else return;
        e.Handled = true;
    }
}
