#pragma once
#include "core/Document.h"

#include <QDoubleSpinBox>

namespace tf {

// A spin box holding a length in millimetres, shown in the project's units.
class LengthBox : public QDoubleSpinBox {
public:
    LengthBox(const char* objectName, double mm)
    {
        setObjectName(objectName);
        setDecimals(3);
        setRange(-1e6, 1e6);
        setKeyboardTracking(false);
        setSuffix(" mm");
        setValue(mm);
        mm_ = mm;
        connect(this, &QDoubleSpinBox::valueChanged, this,
                [this](double v) { mm_ = v * millimetersPer(units_); });
    }
    double mm() const { return mm_; }
    void setMm(double mm)
    {
        const QSignalBlocker block(this);
        mm_ = mm;
        setValue(mm / millimetersPer(units_));
    }
    void setUnits(Units units)
    {
        if (units == units_)
            return;
        const double keep = mm_;
        units_ = units;
        setSuffix(QString(" %1").arg(unitSuffix(units)));
        setDecimals(units == Units::Inches || units == Units::Feet ? 4 : 3);
        setSingleStep(units == Units::Inches ? 0.0625 : units == Units::Feet ? 0.01 : 1);
        setMm(keep);
    }

private:
    Units units_ = Units::Millimeters;
    double mm_ = 0;
};

} // namespace tf
