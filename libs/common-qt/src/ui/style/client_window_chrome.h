#pragma once

class QApplication;
class QObject;
class QWidget;

namespace CommonUi::StylePrivate {

void installClientWindowChrome(QApplication *application, QObject *owner);
void installClientWindowChromeFor(QWidget *window);

}
