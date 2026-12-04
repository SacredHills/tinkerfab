#pragma once
#include "app/Viewport.h"

#include <QLockFile>
#include <QMainWindow>

#include <functional>
#include <future>

class QAction;
class QLabel;
class QProgressDialog;
class QComboBox;
class QTabWidget;
class QMenu;

namespace tf {

struct KnurlSpec;

class AdvancedPanel;
class AiLink;
class ObjectTree;
class PropertiesPanel;
class SculptPanel;
class TexturePanel;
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
    AdvancedPanel& advanced() { return *advanced_; }
    SculptPanel& sculptPanel() { return *sculpt_; }
    TexturePanel& texturePanel() { return *textures_; }
    AiLink& aiLink() { return *aiLink_; }
    // Turn the AI connection on if it was left on.
    void restoreAiLink();
    // Open the drawing window and add what is drawn.
    void sketch();
    ObjectTree& objectTree() { return *tree_; }
    ShapeLibrary& library() { return *library_; }
    QAction* action(const QString& name) const;

    bool openFile(const QString& path);
    enum class Format { Stl, StlText, ThreeMf, Obj, Step };
    // Write `nodes` to `path` on another thread, showing a Cancel box if it is
    // slow. A cancelled export writes nothing.
    Status exportFile(const Document::Nodes& nodes, const QString& path, Format format,
                      bool* cancelled = nullptr);
    // How long a group or export may take before the Cancel box appears.
    int slowGroupDelayMs = 400;
    // Cut a grip into one round object, off the UI thread.
    void knurl(NodeId id, const KnurlSpec& spec);
    // Cut the selected objects with the plane `axis` = `at`.
    void splitSelection(int axis, double at);
    // Ask where to cut, with a preview.
    void splitDialog();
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
    // Build a planned group on another thread, showing a Cancel box if it is
    // slow. False if the person gave up on it.
    bool buildInBackground(std::function<Status()> build, const QString& title,
                           const QString& text, Status& status);
    void remember(const QString& path); // recently used projects
    void fillRecentMenu();
    void about();
    void ungroupSelection();
    void dropToFloor();

    Document doc_;
    AiLink* aiLink_ = nullptr;
    QLabel* aiLabel_ = nullptr;
    QMenu* recentMenu_ = nullptr;
    std::vector<std::future<Status>> abandoned_; // cancelled work still finishing
    bool grouping_ = false;
    Viewport* viewport_;
    PropertiesPanel* properties_;
    AdvancedPanel* advanced_;
    ShapeLibrary* library_;
    SculptPanel* sculpt_;
    TexturePanel* textures_;
    ObjectTree* tree_;
    QTabWidget* tabs_;
    QComboBox* unitsBox_;
    QComboBox* snapBox_;
    Document::Nodes clipboard_;
    int pasteCount_ = 0;
    QString path_;
    QString recoveryFile_;
    std::unique_ptr<QLockFile> recoveryLock_;
};

} // namespace tf
