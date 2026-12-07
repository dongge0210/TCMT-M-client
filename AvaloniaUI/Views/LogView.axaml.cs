using System.Collections.Specialized;
using Avalonia.Controls;
using Avalonia.Interactivity;
using Avalonia.Threading;
using TCMT.Avalonia.ViewModels;

namespace TCMT.Avalonia.Views;

public partial class LogView : UserControl
{
    private ScrollViewer? _scroll;
    private LogViewModel? _viewModel;
    private bool _scrollingToEnd;

    public LogView()
    {
        InitializeComponent();

        Loaded += OnViewLoaded;
        Unloaded += OnViewUnloaded;
    }

    private void OnViewLoaded(object? sender, RoutedEventArgs e)
    {
        _scroll = this.FindControl<ScrollViewer>("LogScroll");
        _viewModel = DataContext as LogViewModel;

        if (_viewModel is not null)
        {
            _viewModel.Entries.CollectionChanged += OnEntriesChanged;
        }
    }

    private void OnViewUnloaded(object? sender, RoutedEventArgs e)
    {
        if (_viewModel is not null)
        {
            _viewModel.Entries.CollectionChanged -= OnEntriesChanged;
        }

        _viewModel = null;
        _scroll = null;
    }

    /// <summary>While following, stick to the newest entry; while paused, stay where the user is reading.</summary>
    private void OnEntriesChanged(object? sender, NotifyCollectionChangedEventArgs e)
    {
        if (_viewModel is { IsFollowing: true })
        {
            Dispatcher.UIThread.Post(() =>
            {
                if (_viewModel is not { IsFollowing: true } || _scroll is null) return;
                _scrollingToEnd = true;
                try { _scroll.ScrollToEnd(); }
                finally { _scrollingToEnd = false; }
            }, DispatcherPriority.Loaded);
        }
    }

    /// <summary>Leaving the end pauses following; coming back to the end resumes it.</summary>
    private void OnLogScrollChanged(object? sender, ScrollChangedEventArgs e)
    {
        if (_viewModel is null || _scroll is null)
        {
            return;
        }

        if (_scrollingToEnd || (_viewModel.IsFollowing && e.ExtentDelta.Y != 0)) return;
        _viewModel.IsFollowing = _scroll.Offset.Y >= _scroll.Extent.Height - _scroll.Viewport.Height - 1d;
    }
}
