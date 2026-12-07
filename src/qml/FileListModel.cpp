#include "FileListModel.h"

#include "core/MenuActionResolver.h"

#include <QVariantMap>

#include <algorithm>
#include <iterator>

FileListModel::FileListModel(QObject* parent) : QAbstractTableModel(parent)
{
    connect(this, &FileListModel::selectionChanged, this, &FileListModel::selectedSizeTextChanged);
}

int FileListModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid())
        return 0;
    return static_cast<int>(mEntries.size());
}

int FileListModel::columnCount(const QModelIndex& parent) const
{
    if (parent.isValid())
        return 0;
    // Name, Modified, Size, link marker -- see FileTableView.qml's header labels.
    // The fourth carries no data of its own: the marker cell reads IsExportedRole
    // like every other cell, and its header is deliberately blank.
    return 4;
}

QVariant FileListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(mEntries.size()))
        return {};

    const FileEntry& entry = mEntries[static_cast<std::size_t>(index.row())];
    switch (role)
    {
        case NameRole:
            return QString::fromStdString(entry.name);
        case SizeRole:
            return static_cast<qulonglong>(entry.sizeBytes);
        case IsFolderRole:
            return entry.isFolder;
        case HandleRole:
            // qulonglong round-trips through QML as a JS double (exact only up to
            // 2^53), same as SizeRole above; MEGA handles stay well under that.
            return static_cast<qulonglong>(entry.handle);
        case HasThumbnailRole:
            return entry.hasThumbnail;
        case IsFavouriteRole:
            return entry.isFavourite;
        case IsExportedRole:
            return entry.isExported;
        case ThumbnailPathRole:
            return mThumbnailPaths[static_cast<std::size_t>(index.row())];
        case ModificationTimeRole:
            return static_cast<qlonglong>(entry.modificationTime);
        case FormattedSizeRole:
            // Folders show a blank size, matching Explorer's convention;
            // SizeRole above stays the raw byte count regardless (the
            // download flow depends on the actual numeric value).
            return entry.isFolder ? QString() : formatExplorerSize(entry.sizeBytes);
        case SelectedRole:
            return mSelectedHandles.count(static_cast<quint64>(entry.handle)) > 0;
        default:
            return {};
    }
}

QHash<int, QByteArray> FileListModel::roleNames() const
{
    return {
        {NameRole, "name"},
        {SizeRole, "sizeBytes"},
        {IsFolderRole, "isFolder"},
        {HandleRole, "handle"},
        {HasThumbnailRole, "hasThumbnail"},
        {IsFavouriteRole, "isFavourite"},
        {IsExportedRole, "isExported"},
        {ThumbnailPathRole, "thumbnailPath"},
        {ModificationTimeRole, "modificationTime"},
        {FormattedSizeRole, "formattedSize"},
        {SelectedRole, "selected"},
    };
}

void FileListModel::setEntries(std::vector<FileEntry> entries)
{
    // A reset makes the views rebuild every delegate and jump back to the top, so a
    // refresh that only dropped rows (a delete, a move out) removes just those rows.
    const std::size_t oldCount = mEntries.size();
    std::vector<std::size_t> keptOldRows; // old row of each new row, when the new list
    bool onlyRemoved = !entries.empty() && entries.size() <= oldCount; // is a subsequence
    if (onlyRemoved)
    {
        keptOldRows.reserve(entries.size());
        std::size_t oldRow = 0;
        for (const FileEntry& entry : entries)
        {
            while (oldRow < oldCount && mEntries[oldRow].handle != entry.handle)
                ++oldRow;
            if (oldRow == oldCount)
            {
                onlyRemoved = false;
                break;
            }
            keptOldRows.push_back(oldRow++);
        }
    }

    if (!onlyRemoved)
    {
        beginResetModel();
        mEntries = std::move(entries);
        mThumbnailPaths.assign(mEntries.size(), QString());
        endResetModel();
    }
    else
    {
        // Back to front, one contiguous run at a time, so earlier rows keep their index.
        std::size_t next = keptOldRows.size();
        std::size_t end = oldCount;
        while (end > 0)
        {
            const std::size_t keptBelow = next > 0 ? keptOldRows[next - 1] + 1 : 0;
            if (keptBelow < end)
            {
                beginRemoveRows(QModelIndex(), static_cast<int>(keptBelow), static_cast<int>(end) - 1);
                mEntries.erase(mEntries.begin() + static_cast<std::ptrdiff_t>(keptBelow),
                               mEntries.begin() + static_cast<std::ptrdiff_t>(end));
                mThumbnailPaths.erase(mThumbnailPaths.begin() + static_cast<std::ptrdiff_t>(keptBelow),
                                      mThumbnailPaths.begin() + static_cast<std::ptrdiff_t>(end));
                endRemoveRows();
            }
            if (next == 0)
                break;
            end = keptOldRows[--next];
        }

        for (std::size_t row = 0; row < entries.size(); ++row)
        {
            if (mEntries[row] == entries[row])
                continue;
            mEntries[row] = std::move(entries[row]);
            const int changed = static_cast<int>(row);
            emit dataChanged(index(changed, 0), index(changed, columnCount() - 1));
        }
    }
    if (!onlyRemoved || mEntries.size() != oldCount)
        emit countChanged(); // the only place the row count ever changes

    // Rows the band was measured against are gone; the gesture's remaining
    // updates would address different items, so drop the session and let the
    // selection stand as pruned.
    mBandActive = false;
    mBandBase.clear();
    mBandFirstHandle.reset();
    mBandLastHandle.reset();

    pruneSelection();
    if (!mSelectedHandles.empty())
        emit selectedSizeTextChanged();
}

void FileListModel::setViewKind(ViewKind kind)
{
    if (mViewKind == kind)
        return;
    mViewKind = kind;
    emit selectionChanged(); // availableActions' NOTIFY: the kind is one of its inputs
}

void FileListModel::setCrossFolderListing(bool crossFolder)
{
    if (mCrossFolderListing == crossFolder)
        return;
    mCrossFolderListing = crossFolder;
    emit selectionChanged(); // availableActions' NOTIFY, as in setViewKind above
}

void FileListModel::setThumbnailPath(quint64 handle, QString path)
{
    for (std::size_t i = 0; i < mEntries.size(); ++i)
    {
        if (mEntries[i].handle == static_cast<std::uint64_t>(handle))
        {
            mThumbnailPaths[i] = std::move(path);
            const int row = static_cast<int>(i);
            emit dataChanged(index(row, 0), index(row, columnCount() - 1), {ThumbnailPathRole});
            return;
        }
    }
    // Row no longer present -- stale async result, same "ignore it" handling
    // as FolderNavigationController::applyResult for other late callbacks.
}

void FileListModel::setFavourite(quint64 handle, bool favourite)
{
    for (std::size_t i = 0; i < mEntries.size(); ++i)
    {
        if (mEntries[i].handle == static_cast<std::uint64_t>(handle))
        {
            mEntries[i].isFavourite = favourite;
            const int row = static_cast<int>(i);
            emit dataChanged(index(row, 0), index(row, columnCount() - 1), {IsFavouriteRole});
            return;
        }
    }
}

void FileListModel::setExported(quint64 handle, bool exported)
{
    const int row = rowForHandle(handle);
    if (row < 0)
        return;

    mEntries[static_cast<std::size_t>(row)].isExported = exported;
    emit dataChanged(index(row, 0), index(row, columnCount() - 1), {IsExportedRole});
}

void FileListModel::selectRow(int row, int modifiers)
{
    if (row < 0 || row >= static_cast<int>(mEntries.size()))
        return;

    const auto mods = static_cast<Qt::KeyboardModifiers>(modifiers);
    const quint64 handle = static_cast<quint64>(mEntries[static_cast<std::size_t>(row)].handle);

    if (mods.testFlag(Qt::ShiftModifier) && mAnchorHandle)
    {
        int anchorRow = rowForHandle(*mAnchorHandle);
        if (anchorRow < 0)
            anchorRow = row; // anchor's row is gone -- fall back to just this row

        const int lo = std::min(anchorRow, row);
        const int hi = std::max(anchorRow, row);
        mSelectedHandles.clear();
        for (int i = lo; i <= hi; ++i)
            mSelectedHandles.insert(
                static_cast<quint64>(mEntries[static_cast<std::size_t>(i)].handle));
    }
    else if (mods.testFlag(Qt::ControlModifier))
    {
        if (mSelectedHandles.count(handle))
            mSelectedHandles.erase(handle);
        else
            mSelectedHandles.insert(handle);
        mAnchorHandle = handle;
    }
    else
    {
        mSelectedHandles.clear();
        mSelectedHandles.insert(handle);
        mAnchorHandle = handle;
    }

    // Shift-click moves the cursor too, unlike the anchor.
    mCursorHandle = handle;

    notifySelectionChanged();
}

void FileListModel::clearSelection()
{
    if (mSelectedHandles.empty())
        return;

    mSelectedHandles.clear();
    mAnchorHandle.reset();
    mCursorHandle.reset();

    notifySelectionChanged();
}

QVariantList FileListModel::selectedHandlesVariant() const
{
    QVariantList result;
    result.reserve(static_cast<qsizetype>(mSelectedHandles.size()));
    for (quint64 handle : mSelectedHandles)
        result.append(handle);
    return result;
}

SelectionSummary FileListModel::selectionSummary() const
{
    SelectionSummary summary;
    for (const FileEntry& entry : mEntries)
    {
        if (!mSelectedHandles.count(static_cast<quint64>(entry.handle)))
            continue;
        if (entry.isFolder)
            ++summary.folderCount;
        else
            ++summary.fileCount;
    }
    return summary;
}

QString FileListModel::selectedSizeText() const
{
    if (mSelectedHandles.empty())
        return QString();
    std::uint64_t total = 0;
    for (const FileEntry& entry : mEntries)
    {
        if (!mSelectedHandles.count(static_cast<quint64>(entry.handle)))
            continue;
        if (entry.isFolder)
            return QString();
        total += entry.sizeBytes;
    }
    return formatExplorerSize(total);
}

QString FileListModel::formatExplorerSize(std::uint64_t bytes)
{
    if (bytes < 1000)
        return QStringLiteral("%1 bytes").arg(bytes);

    // Stops at PB so remainder * 100 below cannot overflow 64 bits.
    static const char* const units[] = {"KB", "MB", "GB", "TB", "PB"};
    std::size_t unit = 0;
    std::uint64_t divisor = 1024;
    while (bytes / divisor >= 1000 && unit + 1 < std::size(units))
    {
        divisor *= 1024;
        ++unit;
    }

    // Truncated, like Explorer: 1.999 GB reads "1.99 GB", never "2.00 GB".
    const std::uint64_t whole = bytes / divisor;
    const std::uint64_t remainder = bytes % divisor;
    QString number = QString::number(whole);
    if (whole < 100)
    {
        const int decimals = whole < 10 ? 2 : 1;
        const std::uint64_t scale = decimals == 2 ? 100 : 10;
        QString fraction = QString::number(remainder * scale / divisor)
                               .rightJustified(decimals, QLatin1Char('0'));
        while (fraction.endsWith(QLatin1Char('0')))
            fraction.chop(1);
        if (!fraction.isEmpty())
            number += QLatin1Char('.') + fraction;
    }
    return number + QLatin1Char(' ') + QLatin1String(units[unit]);
}

QStringList FileListModel::availableActions() const
{
    QStringList actions;
    const MenuContext context{
        mViewKind, MenuSite::FileSelection, selectionSummary(), mCrossFolderListing};
    for (MenuAction action : resolveMenuActions(context))
        actions.append(QString::fromLatin1(menuActionId(action)));
    return actions;
}

QVariantList FileListModel::selectedEntries() const
{
    QVariantList result;
    for (const FileEntry& entry : mEntries)
    {
        if (!mSelectedHandles.count(static_cast<quint64>(entry.handle)))
            continue;
        QVariantMap map;
        map.insert(QStringLiteral("handle"), static_cast<qulonglong>(entry.handle));
        map.insert(QStringLiteral("name"), QString::fromStdString(entry.name));
        map.insert(QStringLiteral("sizeBytes"), static_cast<qulonglong>(entry.sizeBytes));
        map.insert(QStringLiteral("isFolder"), entry.isFolder);
        map.insert(QStringLiteral("isFavourite"), entry.isFavourite);
        map.insert(QStringLiteral("isExported"), entry.isExported);
        map.insert(QStringLiteral("modificationTime"),
                   static_cast<qlonglong>(entry.modificationTime));
        result.append(map);
    }
    return result;
}

std::vector<quint64> FileListModel::selectedHandlesInRowOrder() const
{
    std::vector<quint64> handles;
    handles.reserve(mSelectedHandles.size());
    for (const FileEntry& entry : mEntries)
    {
        if (mSelectedHandles.count(static_cast<quint64>(entry.handle)))
            handles.push_back(static_cast<quint64>(entry.handle));
    }
    return handles;
}

QVariantMap FileListModel::selectedEntry() const
{
    QVariantMap map;
    if (mSelectedHandles.size() != 1)
        return map;

    const int row = rowForHandle(*mSelectedHandles.begin());
    if (row < 0)
        return map;

    const FileEntry& entry = mEntries[static_cast<size_t>(row)];
    map.insert(QStringLiteral("handle"), static_cast<qulonglong>(entry.handle));
    map.insert(QStringLiteral("name"), QString::fromStdString(entry.name));
    map.insert(QStringLiteral("sizeBytes"), static_cast<qulonglong>(entry.sizeBytes));
    map.insert(QStringLiteral("isFolder"), entry.isFolder);
    map.insert(QStringLiteral("isFavourite"), entry.isFavourite);
    map.insert(QStringLiteral("isExported"), entry.isExported);
    return map;
}

QVariantMap FileListModel::entryAt(int row) const
{
    QVariantMap map;
    if (row < 0 || row >= static_cast<int>(mEntries.size()))
        return map;

    const FileEntry& entry = mEntries[static_cast<size_t>(row)];
    map.insert(QStringLiteral("handle"), static_cast<qulonglong>(entry.handle));
    map.insert(QStringLiteral("name"), QString::fromStdString(entry.name));
    map.insert(QStringLiteral("isFolder"), entry.isFolder);
    return map;
}

QVariantList FileListModel::fileEntries() const
{
    QVariantList result;
    result.reserve(static_cast<qsizetype>(mEntries.size()));
    for (const FileEntry& entry : mEntries)
    {
        if (entry.isFolder)
            continue;
        QVariantMap map;
        map.insert(QStringLiteral("handle"), static_cast<qulonglong>(entry.handle));
        map.insert(QStringLiteral("name"), QString::fromStdString(entry.name));
        result.append(map);
    }
    return result;
}

void FileListModel::pruneSelection()
{
    if (mSelectedHandles.empty())
        return;

    std::unordered_set<quint64> stillPresent;
    for (const FileEntry& entry : mEntries)
    {
        const quint64 handle = static_cast<quint64>(entry.handle);
        if (mSelectedHandles.count(handle))
            stillPresent.insert(handle);
    }

    if (stillPresent.size() != mSelectedHandles.size())
    {
        mSelectedHandles = std::move(stillPresent);
        emit selectionChanged();
    }

    if (mAnchorHandle && !mSelectedHandles.count(*mAnchorHandle))
        mAnchorHandle.reset();

    // Cursor prunes on row existence, not selection membership: a Ctrl-click
    // toggling the last selected row off leaves the cursor on that row with
    // an empty selection, and that's meant to survive.
    if (mCursorHandle && rowForHandle(*mCursorHandle) < 0)
        mCursorHandle.reset();
}

void FileListModel::selectAll()
{
    if (mEntries.empty())
        return;

    mSelectedHandles.clear();
    for (const FileEntry& entry : mEntries)
        mSelectedHandles.insert(static_cast<quint64>(entry.handle));

    // Ctrl+A doesn't move Explorer's focus rectangle -- keep the anchor/
    // cursor where they are if they still point at a live row, else seed
    // both from row 0.
    const bool anchorValid = mAnchorHandle && rowForHandle(*mAnchorHandle) >= 0;
    const bool cursorValid = mCursorHandle && rowForHandle(*mCursorHandle) >= 0;
    if (!anchorValid || !cursorValid)
    {
        const quint64 firstHandle = static_cast<quint64>(mEntries.front().handle);
        if (!anchorValid)
            mAnchorHandle = firstHandle;
        if (!cursorValid)
            mCursorHandle = firstHandle;
    }

    notifySelectionChanged();
}

void FileListModel::moveCursor(int delta, int modifiers)
{
    // Nothing selected -- arrow keys stay inert (rather than resurrecting a
    // stale cursor onto a selection nobody asked for).
    if (mSelectedHandles.empty() || !mCursorHandle)
        return;

    const int from = rowForHandle(*mCursorHandle);
    if (from < 0)
        return;

    const int lastRow = static_cast<int>(mEntries.size()) - 1;
    const int target = std::clamp(from + delta, 0, lastRow);
    const quint64 targetHandle =
        static_cast<quint64>(mEntries[static_cast<std::size_t>(target)].handle);

    const auto mods = static_cast<Qt::KeyboardModifiers>(modifiers);
    if (mods.testFlag(Qt::ShiftModifier))
    {
        // Range from the anchor (not from), so repeated Shift+arrow grows/
        // shrinks the same range instead of chasing the cursor.
        int anchorRow = mAnchorHandle ? rowForHandle(*mAnchorHandle) : -1;
        if (anchorRow < 0)
            anchorRow = from;

        const int lo = std::min(anchorRow, target);
        const int hi = std::max(anchorRow, target);
        mSelectedHandles.clear();
        for (int i = lo; i <= hi; ++i)
            mSelectedHandles.insert(
                static_cast<quint64>(mEntries[static_cast<std::size_t>(i)].handle));
    }
    else
    {
        // Ctrl is intentionally not inspected here -- Ctrl+arrow behaves
        // like a plain arrow.
        mSelectedHandles.clear();
        mSelectedHandles.insert(targetHandle);
        mAnchorHandle = targetHandle;
    }

    mCursorHandle = targetHandle;
    notifySelectionChanged();
}

int FileListModel::cursorRow() const
{
    if (!mCursorHandle)
        return -1;
    return rowForHandle(*mCursorHandle);
}

int FileListModel::rowForHandle(quint64 handle) const
{
    for (std::size_t i = 0; i < mEntries.size(); ++i)
    {
        if (mEntries[i].handle == static_cast<std::uint64_t>(handle))
            return static_cast<int>(i);
    }
    return -1;
}

int FileListModel::rowForName(const QString& name) const
{
    const std::string needle = name.toStdString();
    for (std::size_t i = 0; i < mEntries.size(); ++i)
    {
        if (mEntries[i].name == needle)
            return static_cast<int>(i);
    }
    return -1;
}

int FileListModel::findPrefixRow(const QString& prefix, int fromRow) const
{
    const int count = static_cast<int>(mEntries.size());
    if (prefix.isEmpty() || count == 0)
        return -1;

    const int start = (fromRow < 0 || fromRow >= count) ? 0 : fromRow;
    for (int offset = 0; offset < count; ++offset)
    {
        const int row = (start + offset) % count;
        const QString name =
            QString::fromStdString(mEntries[static_cast<std::size_t>(row)].name);
        if (name.startsWith(prefix, Qt::CaseInsensitive))
            return row;
    }
    return -1;
}

void FileListModel::notifySelectionChanged()
{
    emit selectionChanged();
    if (!mEntries.empty())
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {SelectedRole});
}

void FileListModel::notifySelectionChanged(int firstRow, int lastRow)
{
    emit selectionChanged();
    if (firstRow >= 0 && lastRow >= firstRow)
        emit dataChanged(index(firstRow, 0), index(lastRow, columnCount() - 1), {SelectedRole});
}

void FileListModel::beginBandSelection(bool additive)
{
    mBandActive = true;
    mBandBase = additive ? mSelectedHandles : std::unordered_set<quint64>{};
    mBandFirstHandle.reset();
    mBandLastHandle.reset();
}

void FileListModel::updateBandSelection(int firstRow, int lastRow)
{
    // One column of one item per row is the same block as a list.
    applyBandSelection(firstRow, lastRow, 1, 0, 0);
}

void FileListModel::updateBandSelectionGrid(
    int firstGridRow, int lastGridRow, int columns, int firstColumn, int lastColumn)
{
    applyBandSelection(firstGridRow, lastGridRow, columns, firstColumn, lastColumn);
}

void FileListModel::applyBandSelection(
    int firstGridRow, int lastGridRow, int columns, int firstColumn, int lastColumn)
{
    if (!mBandActive)
        return;

    const int rows = static_cast<int>(mEntries.size());
    std::unordered_set<quint64> next = mBandBase;
    std::optional<quint64> bandFirst;
    std::optional<quint64> bandLast;

    const bool covers = firstGridRow >= 0 && lastGridRow >= firstGridRow && columns > 0 &&
                        firstColumn >= 0 && lastColumn >= firstColumn && rows > 0;
    if (covers)
    {
        // Only the high end is clamped, which is what keeps gridRow * columns
        // from overflowing. Clamping the low end as well would drag a band drawn
        // entirely below the last row back onto it.
        const int lastValidGridRow = (rows - 1) / columns;
        const int loRow = firstGridRow;
        const int hiRow = std::min(lastGridRow, lastValidGridRow);
        const int hiColumn = std::min(lastColumn, columns - 1);

        for (int gridRow = loRow; gridRow <= hiRow; ++gridRow)
        {
            for (int column = firstColumn; column <= hiColumn; ++column)
            {
                const int row = gridRow * columns + column;
                if (row < 0 || row >= rows)
                    continue;
                const quint64 handle =
                    static_cast<quint64>(mEntries[static_cast<std::size_t>(row)].handle);
                next.insert(handle);
                if (!bandFirst)
                    bandFirst = handle;
                bandLast = handle;
            }
        }
    }

    // Single pass over the rows: builds the repaint range and decides whether
    // anything changed at all, without an extra set comparison.
    int firstChanged = -1;
    int lastChanged = -1;
    for (int row = 0; row < rows; ++row)
    {
        const quint64 handle = static_cast<quint64>(mEntries[static_cast<std::size_t>(row)].handle);
        if (next.count(handle) == mSelectedHandles.count(handle))
            continue;
        if (firstChanged < 0)
            firstChanged = row;
        lastChanged = row;
    }

    mBandFirstHandle = bandFirst;
    mBandLastHandle = bandLast;

    if (firstChanged < 0)
        return; // band moved, but over nothing that flips a row

    mSelectedHandles = std::move(next);
    notifySelectionChanged(firstChanged, lastChanged);
}

void FileListModel::endBandSelection()
{
    if (!mBandActive)
        return;

    mBandActive = false;
    mBandBase.clear();

    // An empty band is the drag equivalent of a click on empty space.
    mAnchorHandle = mBandFirstHandle;
    mCursorHandle = mBandLastHandle;
    mBandFirstHandle.reset();
    mBandLastHandle.reset();
}

void FileListModel::cancelBandSelection()
{
    if (!mBandActive)
        return;

    applyBandSelection(-1, -1, 0, 0, 0); // empty band -> back to mBandBase
    mBandActive = false;
    mBandBase.clear();
    mBandFirstHandle.reset();
    mBandLastHandle.reset();
}
