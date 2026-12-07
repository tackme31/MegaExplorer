#pragma once
#include "core/FileEntry.h"
#include "core/MenuAction.h"
#include "core/ViewKind.h"

#include <QAbstractTableModel>
#include <QStringList>
#include <QVariantList>

#include <optional>
#include <unordered_set>
#include <vector>

// One per tab, owned jointly by that tab's FolderNavigationController and
// ThumbnailController, and reaching QML only through the former's fileListModel
// property -- never instantiated from QML, so no QML_ELEMENT.
//
// A table model rather than a list model so TableView+HorizontalHeaderView can
// render the Explorer-style detail view. data() still dispatches purely on role
// and ignores index.column(): ListView/GridView only ever query column 0, so the
// grid view keeps working off this same instance.
//
// No headerData() override: header text is Japanese, and the convention here is
// that C++ passes structured fields while QML composes user-facing text -- which
// also sidesteps the MSVC codepage gotcha with non-ASCII literals (FileKind.h).
class FileListModel : public QAbstractTableModel
{
    Q_OBJECT
    Q_PROPERTY(QVariantList selectedHandles READ selectedHandlesVariant NOTIFY selectionChanged)
    Q_PROPERTY(QStringList availableActions READ availableActions NOTIFY selectionChanged)
    // rowCount() is Q_INVOKABLE on its own, but has no NOTIFY, so a QML
    // binding on it would never re-evaluate. The status bar needs one.
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    // Own NOTIFY rather than selectionChanged: a refresh can change a selected
    // file's size without touching the selection, and PreviewPane reloads on
    // every selectionChanged.
    Q_PROPERTY(QString selectedSizeText READ selectedSizeText NOTIFY selectedSizeTextChanged)

public:
    enum Role
    {
        NameRole = Qt::UserRole + 1,
        SizeRole,
        IsFolderRole,
        HandleRole,
        HasThumbnailRole,
        IsFavouriteRole,
        IsExportedRole,
        ThumbnailPathRole,
        ModificationTimeRole,
        FormattedSizeRole,
        SelectedRole,
    };

    explicit FileListModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Removes rows in place when entries is the current list with rows dropped (same
    // order), so a refresh after a delete keeps the scroll position; anything else resets.
    void setEntries(std::vector<FileEntry> entries);

    // Which screen these rows belong to, i.e. the scope axis availableActions()
    // resolves against. Pushed in by the owning FolderNavigationController rather
    // than passed to setEntries(): the two change together, but a defaulted extra
    // parameter would let a forgotten call site read as Cloud Drive.
    void setViewKind(ViewKind kind);

    // Whether the rows on screen may live outside the location the view is at --
    // MenuContext::crossFolderListing. Pushed in like setViewKind above, and for the
    // same reason; the owner is the only thing that can see both the screen and the
    // search box.
    void setCrossFolderListing(bool crossFolder);

    // Updates one role for one row, rather than resetting the model, so the grid
    // doesn't relayout when a thumbnail arrives. No-op if the row is gone.
    void setThumbnailPath(quint64 handle, QString path);

    // Same one-row/one-role update as setThumbnailPath above, and for the same
    // reason: setEntries() would reset the model, which relayouts the grid and
    // drops the scroll position -- too much for toggling one heart.
    void setFavourite(quint64 handle, bool favourite);

    // setFavourite's counterpart for the "has a public link" flag, and one-row for
    // the same reason. No listing is defined by this flag, so unlike a favourite it
    // never removes the row.
    void setExported(quint64 handle, bool exported);

    // modifiers is a Qt::KeyboardModifiers value, passed as int from QML. Plain
    // click replaces the selection and moves the anchor; Ctrl toggles this row and
    // moves the anchor; Shift takes the range from the anchor, falling back to this
    // row alone when the anchor's handle is gone.
    Q_INVOKABLE void selectRow(int row, int modifiers);
    Q_INVOKABLE void clearSelection();

    // Keeps a valid anchor/cursor, else seeds row 0 -- Explorer's Ctrl+A doesn't
    // move the focus rectangle either.
    Q_INVOKABLE void selectAll();

    // delta is a view-computed row offset -- grid geometry is QML-only, so the view
    // does that math. The target is clamped, not wrapped. Shift extends from the
    // anchor without moving it; anything else (Ctrl included) collapses the
    // selection to the target and moves the anchor there.
    Q_INVOKABLE void moveCursor(int delta, int modifiers);

    // Row of the last-touched item, or -1. Not a Q_PROPERTY: it changes on every
    // re-sort and QML only reads it right after moveCursor().
    Q_INVOKABLE int cursorRow() const;

    // Row of the first entry with this name, or -1. Only sound for a node this
    // app just created and is about to reveal: MEGA lets siblings share a name,
    // so a handle is the right key everywhere else.
    int rowForName(const QString& name) const;

    // Type-ahead: the first row at or after fromRow whose name starts with prefix,
    // case-insensitively, wrapping past the end back to row 0. -1 when none match.
    Q_INVOKABLE int findPrefixRow(const QString& prefix, int fromRow) const;

    QVariantList selectedHandlesVariant() const;

    const std::unordered_set<quint64>& selectedHandleSet() const
    {
        return mSelectedHandles;
    }

    // Counts rather than collects -- MenuActionResolver only needs the tallies.
    SelectionSummary selectionSummary() const;

    // Total size of the selected files in Explorer's three-significant-digit form;
    // empty when nothing is selected or the selection holds a folder.
    QString selectedSizeText() const;

    // Explorer's status-bar size: 1024-based, three significant digits.
    static QString formatExplorerSize(std::uint64_t bytes);

    // Stable action IDs for the MenuSite::FileSelection site, in display order. The
    // other sites have no model and no change signal, so they go through the
    // MenuActions singleton instead.
    QStringList availableActions() const;

    // Row-ordered {handle, name, sizeBytes, isFolder, isFavourite, isExported} maps. Walks
    // mEntries, not the
    // unordered mSelectedHandles: callers acting on the selection (bulk download, a
    // drag snapshot) need a stable order.
    Q_INVOKABLE QVariantList selectedEntries() const;
    std::vector<quint64> selectedHandlesInRowOrder() const;

    // The same map as selectedEntries()' elements, but only when exactly one row is
    // selected; empty otherwise. The preview pane runs this on every selection
    // change, where selectedEntries()' full walk of a 600k-row model would not do.
    // Not cursorRow() + entryAt(): the cursor is the last-touched row, which
    // Ctrl+clicking it off the selection leaves pointing at a non-selected row.
    Q_INVOKABLE QVariantMap selectedEntry() const;

    // One row's {handle, name, isFolder}, empty when out of range. Drag/drop
    // handlers can't reach data() from QML -- the Role enum isn't exposed there.
    Q_INVOKABLE QVariantMap entryAt(int row) const;

    // Row-ordered {handle, name} maps for every non-folder row. The viewer window
    // takes this once when it opens and walks its own copy: it outlives the tab it
    // was opened from, so holding the model would leave it on a destroyed object.
    Q_INVOKABLE QVariantList fileEntries() const;

    // Row index for handle within mEntries, or -1 if not present. Public and
    // invokable because the viewer is handed a handle and has to walk the rows
    // around it; the selection and cursor code below is the internal caller.
    Q_INVOKABLE int rowForHandle(quint64 handle) const;

    // Rubber-band selection is a session: begin on press, update per move, end or
    // cancel on release. Covered rows are recomputed from scratch each update, so
    // shrinking the rectangle deselects again; what the band adds is layered over
    // mBandBase, the selection as it was at press (empty unless additive).
    Q_INVOKABLE void beginBandSelection(bool additive);

    // List view: the band covers the contiguous rows [firstRow, lastRow].
    // Pass (-1, -1) for a band that currently covers nothing.
    Q_INVOKABLE void updateBandSelection(int firstRow, int lastRow);

    // Grid view: the band covers a rectangular block of the grid, where
    // model row = gridRow * columns + gridColumn. Same (-1, -1) convention.
    Q_INVOKABLE void updateBandSelectionGrid(
        int firstGridRow, int lastGridRow, int columns, int firstColumn, int lastColumn);

    // Leaves the selection as it stands and puts the anchor/cursor on the band's
    // first/last row, so a Shift+click afterwards extends from where the band began.
    Q_INVOKABLE void endBandSelection();

    // Restores the selection the drag started from (DragHandler's onCanceled).
    Q_INVOKABLE void cancelBandSelection();

signals:
    void selectionChanged();
    void countChanged();
    void selectedSizeTextChanged();

private:
    // Drops selected/anchor handles no longer in mEntries. Handles are globally
    // unique per node, so this alone clears the selection on navigation while
    // preserving it across a same-folder re-sort -- no caller-side special-casing.
    void pruneSelection();

    // Common tail of every selection mutator: selectionChanged() plus a full-table
    // dataChanged(SelectedRole) so both views repaint.
    void notifySelectionChanged();

    // Same, restricted to [firstRow, lastRow]: band updates run once per mouse move,
    // and repainting every row of a 600k-row folder per frame would be pointless.
    void notifySelectionChanged(int firstRow, int lastRow);

    // Shared body of both updateBandSelection* overloads; emits only over the rows
    // whose selected state actually flipped.
    void applyBandSelection(
        int firstGridRow, int lastGridRow, int columns, int firstColumn, int lastColumn);

    ViewKind mViewKind = ViewKind::CloudDrive;
    bool mCrossFolderListing = false;
    std::vector<FileEntry> mEntries;
    // Parallel to mEntries. Kept out of FileEntry so that stays Qt-free SDK domain
    // data, not a session-local GUI cache.
    std::vector<QString> mThumbnailPaths;
    std::unordered_set<quint64> mSelectedHandles;
    std::optional<quint64> mAnchorHandle; // last click anchor, for Shift-range
    std::optional<quint64> mCursorHandle; // last-touched row, for keyboard nav

    // Rubber-band session state, all meaningless while inactive.
    bool mBandActive = false;
    std::unordered_set<quint64> mBandBase;   // selection at press, for Ctrl+band
    std::optional<quint64> mBandFirstHandle; // first/last row the band covers,
    std::optional<quint64> mBandLastHandle;  // become anchor/cursor on end
};
