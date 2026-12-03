#pragma once
#include "app/Viewport.h"

#include <QLockFile>
#include <QMainWindow>

class QAction;
class QComboBox;
class QDockWidget;

namespace tf {

class ObjectTree;
class PropertiesPanel;
class ShapeLibrary;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    // recoveryDir: where autosaves go. Empty disables autosave (tests).
    explicit MainWindow(const QString& recoveryDir = {}, QWidget* parent = nullptr);
    ~MainWindow() override;

    Document& document() { return doc_; }
    Viewport& viewport() { return *viewport_; }
    PropertiesPanel& properties() { return *properties_; }
    ObjectTree& objectTree() { return *tree_; }
    ShapeLibrary& library() { return *library_; }
    QAction* action(const QString& name) const;

    bool openFile(const QString& path);
    // Add a file's shape to the scene, selected and in view.
    bool importModel(const QString& path, double unitMm = 1.0);
    // As above, asking for units first where the file has none.
    void importPaths(const QStringList& paths);
    // Offer to restore work left behind by a crashed session.
    void offerRecovery();
    void autosave();

protected:
    void closeEvent(QCloseEvent* e) override;
    void dragEnterEvent(QDragEnterEvent* e) override;
    void dropEvent(QDropEvent* e) override;

private:
    void createActions();
    void report(const Status& status);
    void documentChanged();
    void updateActions();
    bool maybeDiscard();
    void newProject();
    void openDialog();
    void importDialog();
    bool save();
    bool saveAs();
    void exportDialog(bool selectionOnly);
    void copy();
    void paste();
    void groupSelection(GroupOp op);
    void ungroupSelection();
    void dropToFloor();

    Document doc_;
    Viewport* viewport_;
    PropertiesPanel* properties_;
    ShapeLibrary* library_;
    ObjectTree* tree_;
    QDockWidget* treeDock_;
    QComboBox* unitsBox_;
    QComboBox* snapBox_;
    Document::Nodes clipboard_;
    int pasteCount_ = 0;
    QString path_;
    QString recoveryFile_;
    std::unique_ptr<QLockFile> recoveryLock_;
};

} // namespace tf
