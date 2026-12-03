#pragma once
#include "core/Document.h"

#include <QWidget>

class QCheckBox;
class QDoubleSpinBox;
class QFontComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QSpinBox;

namespace tf {

class Viewport;

// Exact values for the current selection.
class PropertiesPanel : public QWidget {
    Q_OBJECT
public:
    PropertiesPanel(Document& doc, Viewport& viewport, QWidget* parent = nullptr);
    void refresh();

private:
    void edit(const std::function<void(Node&)>& change);
    void chooseColor(const QColor& color);
    void applyText();

    Document& doc_;
    Viewport& viewport_;
    bool refreshing_ = false;

    QLabel* hint_;
    QWidget* body_;
    QWidget* single_; // rows that only make sense for one object
    QLineEdit* name_;
    QWidget* textBox_; // only for text objects
    QLineEdit* text_;
    QFontComboBox* font_;
    QCheckBox* bold_;
    QDoubleSpinBox* letterSize_;
    QPushButton* solid_;
    QPushButton* hole_;
    QSlider* transparency_;
    QPushButton* smooth_; // pulled-up sketches only
    QDoubleSpinBox* size_[3];
    QDoubleSpinBox* position_[3];
    QDoubleSpinBox* rotation_[3];
    QDoubleSpinBox* radius_;
    QDoubleSpinBox* wall_;
    QSpinBox* sides_;
    QFormLayout* extras_;
    QCheckBox* lockProportions_;
    QCheckBox* locked_;
};

} // namespace tf
