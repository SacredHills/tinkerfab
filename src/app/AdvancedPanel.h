#pragma once
#include "core/Document.h"
#include "core/Shaping.h"
#include "core/Threads.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QToolBox;

namespace tf {

class LengthBox;
class Viewport;

// The tools beyond basic modelling: edges, hollowing, patterns, threads, sketching.
class AdvancedPanel : public QWidget {
    Q_OBJECT
public:
    AdvancedPanel(Document& doc, Viewport& viewport, QWidget* parent = nullptr);
    void refresh();
    // The screw settings as they stand in the panel.
    ThreadSpec threadSpec() const;

signals:
    void sketchRequested();
    void knurlRequested(tf::NodeId id, const tf::KnurlSpec& spec);

protected:
    void hideEvent(QHideEvent* e) override;

private:
    QWidget* edgesPage();
    QWidget* hollowPage();
    QWidget* patternPage();
    QWidget* threadPage();
    QWidget* sketchPage();
    QWidget* knurlPage();
    void report(const Status& status, const QString& done = {});
    NodePtr single() const;
    void applyEdges();
    void applyHollow();
    void applyPattern();
    void addThread();
    void updateThread();
    void choosePreset(); // fill the sizes from the standard size chosen
    void showThreadRows();
    void showSpec(const ThreadSpec& spec);

    Document& doc_;
    Viewport& viewport_;
    std::vector<LengthBox*> lengths_;
    LengthBox* length(const char* name, double mm);
    NodeId shownThread_ = 0;
    std::shared_ptr<const ThreadSpec> shownSpec_;

    QToolBox* pages_;
    QComboBox* knurlStyle_;
    QSpinBox* knurlCount_;
    LengthBox *knurlDepth_, *knurlTop_, *knurlBottom_;
    QPushButton* knurl_;
    QPushButton *pick_, *allEdges_, *applyEdges_;
    QComboBox* edgeStyle_;
    LengthBox* edgeSize_;
    QLabel* edgeCount_;

    LengthBox* wall_;
    QComboBox* openSide_;
    QPushButton* hollow_;

    QComboBox* patternType_;
    QSpinBox *countX_, *countY_, *count_;
    LengthBox *stepX_, *stepY_, *radius_;
    QDoubleSpinBox* angle_;
    QCheckBox* turn_;
    QWidget *gridRows_, *circleRows_;
    QPushButton* repeat_;

    QComboBox *threadType_, *preset_, *head_;
    LengthBox *diameter_, *pitch_, *threadLength_, *headWidth_, *headHeight_, *gap_;
    QCheckBox* leftHand_;
    QLabel *headLabel_, *widthLabel_, *heightLabel_, *lengthLabel_, *perInch_;
    QPushButton *addThread_, *updateThread_;
};

} // namespace tf
