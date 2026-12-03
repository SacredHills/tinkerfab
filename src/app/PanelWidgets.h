#pragma once
// Small helpers shared by the tool panels.
#include "core/Document.h"

#include <QComboBox>
#include <QLabel>
#include <QPushButton>

namespace tf {

inline QLabel* note(const QString& text)
{
    auto* l = new QLabel(text);
    l->setWordWrap(true);
    return l;
}

inline QPushButton* button(const char* name, const QString& text)
{
    auto* b = new QPushButton(text);
    b->setObjectName(name);
    b->setMinimumHeight(30);
    return b;
}

inline QComboBox* combo(const char* name, const QStringList& items)
{
    auto* c = new QComboBox;
    c->setObjectName(name);
    c->addItems(items);
    c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    c->setMinimumContentsLength(8);
    return c;
}

// Run a geometry operation, turning its errors into a message.
inline Status attempt(const std::function<void()>& work)
{
    try {
        work();
        return {};
    } catch (const GeometryError& e) {
        return Status::fail(e.what());
    } catch (const std::exception&) {
        return Status::fail("That could not be done with this shape.");
    }
}

} // namespace tf
