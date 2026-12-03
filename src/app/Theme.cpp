#include "app/Theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

namespace tf {

void applyTheme(QApplication& app)
{
    app.setStyle(QStyleFactory::create("Fusion"));

    const QColor window(45, 50, 56), base(33, 37, 42), button(58, 64, 72);
    const QColor text(228, 232, 238), faded(122, 130, 142), accent(61, 139, 214);
    QPalette p;
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, window);
    p.setColor(QPalette::Button, button);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::PlaceholderText, faded);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::ToolTipBase, base);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Light, QColor(84, 92, 103));
    p.setColor(QPalette::Midlight, QColor(70, 77, 86));
    p.setColor(QPalette::Mid, QColor(52, 58, 65));
    p.setColor(QPalette::Dark, QColor(28, 31, 36));
    p.setColor(QPalette::Shadow, QColor(14, 16, 18));
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, faded);
    app.setPalette(p);

    app.setStyleSheet(R"(
        QToolBar, QMenuBar, QStatusBar {
            background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                        stop:0 #3b424a, stop:1 #2d3238);
        }
        QToolBar { border: none; border-bottom: 1px solid #1c1f24; spacing: 2px; padding: 3px; }
        QToolBar::separator { background: #555d68; width: 1px; margin: 6px 5px; }
        QToolButton { border: 1px solid transparent; border-radius: 5px; padding: 3px; }
        QToolButton:hover { background: #4a525d; border-color: #5d6773; }
        QToolButton:pressed { background: #23272c; }
        QMenu { background: #2d3238; border: 1px solid #555d68; }
        QMenu::item:selected { background: #3d8bd6; color: white; }
        QMenu::item:disabled { color: #7a828e; }
        QDockWidget::title { background: #394047; padding: 6px 8px; border-bottom: 1px solid #1c1f24; }
        QTabWidget#sideTabs::pane, QTabWidget#leftTabs::pane { border: none; border-top: 1px solid #1c1f24; }
        QTabWidget#sideTabs QTabBar::tab, QTabWidget#leftTabs QTabBar::tab {
            background: #2d3238; color: #aab4c2; padding: 8px 10px;
            border: none; border-bottom: 3px solid transparent;
        }
        QTabWidget#sideTabs QTabBar::tab:selected, QTabWidget#leftTabs QTabBar::tab:selected {
            background: #394047; color: white; border-bottom-color: #3d8bd6;
        }
        QPushButton {
            background: #3a4048; border: 1px solid #555d68; border-radius: 5px; padding: 4px 10px;
        }
        QPushButton:hover { background: #4a525d; }
        QPushButton:checked { background: #3d8bd6; border-color: #6cb0ee; color: white; }
        QGroupBox { border: 1px solid #4a525c; border-radius: 6px; margin-top: 18px; padding-top: 6px; }
        QGroupBox::title { subcontrol-origin: margin; left: 4px; color: #aab4c2; }
        QListWidget, QTreeWidget { border: 1px solid #4a525c; border-radius: 6px; }
        QToolTip { background: #21252a; color: #e4e8ee; border: 1px solid #555d68; }
    )");
}

} // namespace tf
