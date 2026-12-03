#pragma once
#include "core/Document.h"

#include <QWidget>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QPushButton;
class QSlider;

namespace tf {

class LengthBox;
class Viewport;

// Clay: melt shapes into one skin and brush it.
class SculptPanel : public QWidget {
    Q_OBJECT
public:
    SculptPanel(Document& doc, Viewport& viewport, QWidget* parent = nullptr);
    void refresh();

protected:
    void hideEvent(QHideEvent* e) override;

private:
    LengthBox* length(const char* name, double mm);
    NodePtr single() const;
    void report(const Status& status, const QString& done = {});
    void blendIntoClay(const Document::Ids& ids, double softness);
    void sendBrush(); // tell the view how the brush is set

    Document& doc_;
    Viewport& viewport_;
    std::vector<LengthBox*> lengths_;
    LengthBox *softness_, *brushSize_;
    QComboBox* detail_;
    QSlider* strength_;
    QCheckBox *mirror_, *addDetail_;
    QButtonGroup* brushes_;
    QPushButton *makeClay_, *sculptButton_, *evenOut_;
};

} // namespace tf
