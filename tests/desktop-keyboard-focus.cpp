// SPDX-License-Identifier: GPL-3.0-or-later
// The runner compiles the production event/navigation/selection methods below
// against an in-memory grid. Only file-system, compositor and layout dependencies
// are adapted; focus delivery and selection use real Qt widgets and models.
#include <QtTest>
#include <QAbstractItemView>
#include <QApplication>
#include <QContextMenuEvent>
#include <QLineEdit>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QUrl>

#include "global/coorinate.h"
#include "model/dfileselectionmodel.h"

using DUrl = QUrl;

namespace Wayland {
class LayerShellHelper
{
public:
    static bool isWayland() { return wayland; }
    inline static bool wayland = true;
};
}

class DApplication
{
public:
    static bool isWayland() { return Wayland::LayerShellHelper::isWayland(); }
};

namespace DFMGlobal {
bool keyCtrlIsPressed() { return QApplication::keyboardModifiers().testFlag(Qt::ControlModifier); }
bool keyShiftIsPressed() { return QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier); }
}

class GridManager
{
public:
    static GridManager *instance() { static GridManager grid; return &grid; }
    QMap<int, QString> items;
    QString firstItemId() const { return items.isEmpty() ? QString() : items.first(); }
    QString lastItemId() const { return items.isEmpty() ? QString() : items.last(); }
    QString itemId(int x, int y) const
    {
        return x >= 0 && x < 3 && y >= 0 && y < 3 ? items.value(x * 3 + y) : QString();
    }
    bool isEmpty(int x, int y) const { return itemId(x, y).isEmpty(); }
    QPoint position(const QString &id) const
    {
        const int cell = items.key(id, -1);
        return cell < 0 ? QPoint(-1, -1) : QPoint(cell / 3, cell % 3);
    }
};

class DesktopModel : public QStandardItemModel
{
public:
    using QStandardItemModel::QStandardItemModel;
    using QStandardItemModel::index;
    DUrl getUrlByIndex(const QModelIndex &index) const { return index.data(Qt::UserRole).toUrl(); }
    QModelIndex index(const DUrl &url) const
    {
        for (int row = 0; row < rowCount(); ++row) {
            const QModelIndex candidate = index(row, 0);
            if (getUrlByIndex(candidate) == url)
                return candidate;
        }
        return {};
    }
};

class DesktopItemDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QModelIndex editingIndex() const { return editing; }
    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option,
                          const QModelIndex &index) const override
    {
        editing = index;
        return QStyledItemDelegate::createEditor(parent, option, index);
    }
    void destroyEditor(QWidget *editor, const QModelIndex &index) const override
    {
        editing = QPersistentModelIndex();
        QStyledItemDelegate::destroyEditor(editor, index);
    }
private:
    mutable QPersistentModelIndex editing;
};

struct CursorState
{
#include "production-cursor-state.h"
    int rowCount = 3;
    int colCount = 3;
    bool mousePressed = false;
    bool showSelectRect = false;
    QPoint lastPos;
    QRect selectRect;
    QItemSelection beforeMoveSelection;
    bool isVaildCoordinate(Coordinate coord) const
    {
        const QPoint pos = coord.position();
        return pos.x() >= 0 && pos.x() < colCount && pos.y() >= 0 && pos.y() < rowCount;
    }
};

class CanvasGridView : public QAbstractItemView
{
public:
    CanvasGridView()
    {
        setAttribute(Qt::WA_ShowWithoutActivating);
        setSelectionMode(ExtendedSelection);
        setEditTriggers(EditKeyPressed);
        setModel(new DesktopModel(this));
        setSelectionModel(new DFileSelectionModel(model(), this));
        setItemDelegate(new DesktopItemDelegate(this));
        GridManager::instance()->items.clear();
        for (int cell = 0; cell < 9; ++cell) {
            const QString id = QStringLiteral("file:///icon-%1").arg(cell);
            auto *item = new QStandardItem(QString::number(cell));
            item->setData(QUrl(id), Qt::UserRole);
            model()->appendRow(item);
            GridManager::instance()->items.insert(cell, id);
        }
        resize(300, 300);
    }
    DesktopModel *model() const { return static_cast<DesktopModel *>(QAbstractItemView::model()); }
    DFileSelectionModel *selectionModel() const
    {
        return static_cast<DFileSelectionModel *>(QAbstractItemView::selectionModel());
    }
    DesktopItemDelegate *itemDelegate() const
    {
        return static_cast<DesktopItemDelegate *>(QAbstractItemView::itemDelegate());
    }
    QRect visualRect(const QModelIndex &index) const override
    {
        if (!index.isValid())
            return {};
        const QPoint cell = GridManager::instance()->position(model()->getUrlByIndex(index).toString());
        return QRect(cell.x() * 80, cell.y() * 80, 80, 80);
    }
    QRect rectForIndex(const QModelIndex &index) const { return visualRect(index); }
    QPoint gridAt(const QPoint &point) const { return {point.x() / 80, point.y() / 80}; }
    QModelIndex indexAt(const QPoint &point) const override
    {
        if (!viewport()->rect().contains(point))
            return {};
        const QPoint cell = gridAt(point);
        return model()->index(DUrl(GridManager::instance()->itemId(cell.x(), cell.y())));
    }
    void scrollTo(const QModelIndex &index, ScrollHint) override { viewport()->update(visualRect(index)); }
    int horizontalOffset() const override { return 0; }
    int verticalOffset() const override { return 0; }
    QList<QRect> itemPaintGeomertys(const QModelIndex &index) const { return {visualRect(index)}; }
    QStringList selectedUrls() const
    {
        QStringList urls;
        for (const QModelIndex &index : selectionModel()->selectedIndexes())
            urls.append(model()->getUrlByIndex(index).toString());
        return urls;
    }
    void updateCanvas() { viewport()->update(); }
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override
    {
        if (!handleArrowKey(event))
            QAbstractItemView::keyPressEvent(event);
    }
    bool handleArrowKey(QKeyEvent *event);
    QModelIndex moveCursor(CursorAction action, Qt::KeyboardModifiers modifiers) override;
    QModelIndex moveCursorGrid(CursorAction action, Qt::KeyboardModifiers modifiers);
    QModelIndex firstIndex();
    QModelIndex lastIndex();
    void setSelection(const QRect &rect, QItemSelectionModel::SelectionFlags command) override;
    void setSelection(const QRect &rect, QItemSelectionModel::SelectionFlags command, bool byIconRect);
    bool isIndexHidden(const QModelIndex &index) const override;
    QRegion visualRegionForSelection(const QItemSelection &selection) const override;

    CursorState state;
    CursorState *d = &state;
};

#include "production-canvas-methods.h"

class DesktopKeyboardFocusTest : public QObject
{
    Q_OBJECT
private:
    static void activate(CanvasGridView &view)
    {
        view.show();
        view.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&view));
        // Reproduce an active layer surface without focus on its icon view.
        view.clearFocus();
        QEvent activateEvent(QEvent::WindowActivate);
        QApplication::sendEvent(&view, &activateEvent);
    }
    static void pressArrow(int key)
    {
        // Deliver to the actual focus widget, not directly to the view under test.
        QVERIFY(QApplication::focusWidget());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key(key));
    }

private slots:
    void activationFocus()
    {
        CanvasGridView view;
        activate(view);
        QVERIFY(view.testAttribute(Qt::WA_ShowWithoutActivating));
        QCOMPARE(QApplication::focusWidget(), &view);
        QVERIFY(view.hasFocus());
    }

    void activationKeepsEditor()
    {
        CanvasGridView view;
        activate(view);
        view.setCurrentIndex(view.model()->index(4, 0));
        view.edit(view.currentIndex());
        auto *editor = view.findChild<QLineEdit *>();
        QVERIFY(editor);
        editor->setFocus();
        QVERIFY(view.itemDelegate()->editingIndex().isValid());
        QEvent activateEvent(QEvent::WindowActivate);
        QApplication::sendEvent(&view, &activateEvent);
        QCOMPARE(QApplication::focusWidget(), editor);
        QTest::keyClick(editor, Qt::Key_Home);
        QTest::keyClicks(editor, "renamed-");
        QCOMPARE(editor->text(), QStringLiteral("renamed-4"));
    }

    void firstArrowAfterActivation_data()
    {
        QTest::addColumn<int>("key");
        QTest::newRow("up") << int(Qt::Key_Up);
        QTest::newRow("down") << int(Qt::Key_Down);
        QTest::newRow("left") << int(Qt::Key_Left);
        QTest::newRow("right") << int(Qt::Key_Right);
    }

    void firstArrowAfterActivation()
    {
        QFETCH(int, key);
        CanvasGridView view;
        activate(view);
        const QModelIndex first = view.model()->index(0, 0);
        // Keep Qt's focus-in state intact: first icon current, nothing selected.
        QCOMPARE(view.currentIndex(), first);
        QVERIFY(view.selectionModel()->selectedIndexes().isEmpty());
        pressArrow(key);
        QCOMPARE(view.currentIndex(), first);
        QCOMPARE(view.selectionModel()->selectedIndexes(), QModelIndexList{first});
        pressArrow(Qt::Key_Down);
        const QModelIndex next = view.model()->index(1, 0);
        QCOMPARE(view.currentIndex(), next);
        QCOMPARE(QModelIndex(view.d->currentCursorIndex), next);
        QCOMPARE(view.selectionModel()->selectedIndexes(), QModelIndexList{next});
    }

    void arrows_data()
    {
        QTest::addColumn<int>("key");
        QTest::addColumn<int>("state");
        QTest::addColumn<int>("expected");
        const int keys[] = {Qt::Key_Up, Qt::Key_Down, Qt::Key_Left, Qt::Key_Right};
        const int destinations[] = {3, 5, 1, 7};
        const char *states[] = {"empty", "selected", "invalid-cursor", "unselected-cursor",
                                "outdated-selected-cursor", "selection-without-current",
                                "empty-selection-with-current"};
        const char *directions[] = {"up", "down", "left", "right"};
        for (int state = 0; state < 7; ++state) {
            for (int direction = 0; direction < 4; ++direction) {
                const QByteArray name = QByteArray(states[state]) + '-' + directions[direction];
                QTest::newRow(name.constData()) << keys[direction] << state
                    << ((state == 0 || state == 6) ? 0 : destinations[direction]);
            }
        }
    }

    void arrows()
    {
        QFETCH(int, key);
        QFETCH(int, state);
        QFETCH(int, expected);
        CanvasGridView view;
        activate(view);
        view.selectionModel()->clear();
        view.d->currentCursorIndex = QModelIndex();
        const QModelIndex selected = view.model()->index(4, 0);
        if (state != 0) {
            view.selectionModel()->setCurrentIndex(selected, QItemSelectionModel::ClearAndSelect);
            view.d->currentCursorIndex = selected;
        }
        if (state == 2)
            view.d->currentCursorIndex = QModelIndex();
        if (state == 3 || state == 4)
            view.d->currentCursorIndex = view.model()->index(1, 0);
        if (state == 4)
            view.QAbstractItemView::selectionModel()->select(view.model()->index(1, 0), QItemSelectionModel::Select);
        if (state == 5) {
            view.selectionModel()->setCurrentIndex({}, QItemSelectionModel::NoUpdate);
            view.d->currentCursorIndex = QModelIndex();
        }
        if (state == 6)
            view.clearSelection();
        pressArrow(key);
        const QModelIndex destination = view.model()->index(expected, 0);
        QCOMPARE(view.currentIndex(), destination);
        QCOMPARE(QModelIndex(view.d->currentCursorIndex), destination);
        QCOMPARE(view.selectionModel()->selectedIndexes(), QModelIndexList{destination});
        // A second key must continue from the newly selected icon.
        pressArrow(Qt::Key_Down);
        const QModelIndex next = view.model()->index(qMin(expected + 1, 8), 0);
        QCOMPARE(view.currentIndex(), next);
        QCOMPARE(view.selectionModel()->selectedIndexes(), QModelIndexList{next});
    }

    void emptyDesktop()
    {
        CanvasGridView view;
        activate(view);
        const QModelIndex selected = view.model()->index(4, 0);
        view.selectionModel()->setCurrentIndex(selected, QItemSelectionModel::ClearAndSelect);
        view.d->currentCursorIndex = selected;
        QCOMPARE(view.selectionModel()->selectedIndexes(), QModelIndexList{selected});
        view.model()->clear();
        GridManager::instance()->items.clear();
        for (int key : {Qt::Key_Up, Qt::Key_Down, Qt::Key_Left, Qt::Key_Right}) {
            pressArrow(key);
            QVERIFY(!view.currentIndex().isValid());
            QVERIFY(!view.d->currentCursorIndex.isValid());
            QVERIFY(view.selectionModel()->selectedIndexes().isEmpty());
        }
    }

    void removedCursor()
    {
        CanvasGridView view;
        activate(view);
        const QModelIndex removed = view.model()->index(4, 0);
        view.selectionModel()->setCurrentIndex(removed, QItemSelectionModel::ClearAndSelect);
        view.d->currentCursorIndex = removed;
        QCOMPARE(view.selectionModel()->selectedIndexes(), QModelIndexList{removed});
        view.model()->removeRow(4);
        GridManager::instance()->items.remove(4);
        QVERIFY(!view.d->currentCursorIndex.isValid());
        QVERIFY(view.selectionModel()->selectedIndexes().isEmpty());
        pressArrow(Qt::Key_Down);
        QCOMPARE(view.currentIndex(), view.model()->index(0, 0));
        QCOMPARE(view.selectionModel()->selectedIndexes(), QModelIndexList{view.currentIndex()});
    }

    void forwardedWallpaperClick()
    {
        CanvasGridView view;
        QWidget wallpaper;
        wallpaper.setAttribute(Qt::WA_ShowWithoutActivating);
        wallpaper.setGeometry(0, 0, 600, 600);
        wallpaper.installEventFilter(&view);
        wallpaper.show();
        view.move(100, 100);
        activate(view);
        view.clearFocus();
        const QPoint local(10, 10);
        const QPoint global = wallpaper.mapToGlobal(local);
        QMouseEvent press(QEvent::MouseButtonPress, local, local, global,
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&wallpaper, &press);
        QCOMPARE(QApplication::focusWidget(), &view);
        QMouseEvent release(QEvent::MouseButtonRelease, local, local, global,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&wallpaper, &release);
    }
};

QTEST_MAIN(DesktopKeyboardFocusTest)
#include "desktop-keyboard-focus.moc"
