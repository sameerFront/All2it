#pragma once
#include <QStringList>

class QWidget;

namespace a2::posix {

// Facts about files for systems or desktops whose own properties window cannot be opened from another program.
void showProperties(const QStringList& paths, QWidget* owner);

}  // namespace a2::posix
