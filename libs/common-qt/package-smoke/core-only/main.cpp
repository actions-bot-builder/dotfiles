#include <common-qt/ini_document.h>

int main() {
  const CommonUi::IniDocument document =
      CommonUi::IniDocument::parse(QStringLiteral("[section]\nkey=value\n"));
  return document.value(QStringLiteral("section"), QStringLiteral("key")) ==
                 QStringLiteral("value")
             ? 0
             : 1;
}
