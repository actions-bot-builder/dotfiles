#include "layoutdef.h"
#include "parser.h"
#include <common-qt/theme.h>
#include <QRegularExpression>

QPair<QString, QString> getSpanishLegends(const QString &key) {
  static const QHash<QString, QPair<QString, QString>> legends = {{"esc", {"Esc", ""}},
                                                                  {"`", {"º", "\\  ª"}},
                                                                  {"1", {"1", "!  |"}},
                                                                  {"2", {"2", "\"  @"}},
                                                                  {"3", {"3", "·  #"}},
                                                                  {"4", {"4", "$  ~"}},
                                                                  {"5", {"5", "%  €"}},
                                                                  {"6", {"6", "&  ¬"}},
                                                                  {"7", {"7", "/"}},
                                                                  {"8", {"8", "("}},
                                                                  {"9", {"9", ")"}},
                                                                  {"0", {"0", "="}},
                                                                  {"-", {"'", "?"}},
                                                                  {"=", {"¡", "¿"}},
                                                                  {"⌫", {"⌫", ""}},
                                                                  {"bspc", {"⌫", ""}},
                                                                  {"tab", {"⇥", ""}},
                                                                  {"q", {"Q", ""}},
                                                                  {"w", {"W", ""}},
                                                                  {"e", {"E", "€"}},
                                                                  {"r", {"R", ""}},
                                                                  {"t", {"T", ""}},
                                                                  {"y", {"Y", ""}},
                                                                  {"u", {"U", ""}},
                                                                  {"i", {"I", ""}},
                                                                  {"o", {"O", ""}},
                                                                  {"p", {"P", ""}},
                                                                  {"{", {"`", "^  ["}},
                                                                  {"}", {"+", "*  ]"}},
                                                                  {"caps", {"⇪", ""}},
                                                                  {"a", {"A", ""}},
                                                                  {"s", {"S", ""}},
                                                                  {"d", {"D", ""}},
                                                                  {"f", {"F", ""}},
                                                                  {"g", {"G", ""}},
                                                                  {"h", {"H", ""}},
                                                                  {"j", {"J", ""}},
                                                                  {"k", {"K", ""}},
                                                                  {"l", {"L", ""}},
                                                                  {";", {"Ñ", ""}},
                                                                  {"'", {"´", "¨  {"}},
                                                                  {"\\", {"ç", "Ç  }"}},
                                                                  {"↩", {"↩", ""}},
                                                                  {"ret", {"↩", ""}},
                                                                  {"lsft", {"⇧", ""}},
                                                                  {"<", {"<", ">"}},
                                                                  {"z", {"Z", ""}},
                                                                  {"x", {"X", ""}},
                                                                  {"c", {"C", ""}},
                                                                  {"v", {"V", ""}},
                                                                  {"b", {"B", ""}},
                                                                  {"n", {"N", ""}},
                                                                  {"m", {"M", ""}},
                                                                  {",", {",", ";"}},
                                                                  {".", {".", ":"}},
                                                                  {"/", {"-", "_"}},
                                                                  {"rsft", {"⇧", ""}},
                                                                  {"lmet", {"◆", "Super"}},
                                                                  {"lalt", {"⎇", "Alt"}},
                                                                  {"spc", {"␣", "Space"}},
                                                                  {"up", {"▲", ""}},
                                                                  {"left", {"◀", ""}},
                                                                  {"down", {"▼", ""}},
                                                                  {"right", {"▶", ""}},
                                                                  {"calc", {"M1", "Calc"}},
                                                                  {"srch", {"M2", "Srch"}},
                                                                  {"micmute", {"M2", "Mic"}},
                                                                  {"file", {"M3", "File"}},
                                                                  {"mail", {"M4", "Mail"}},
                                                                  {"f23", {"F23", ""}},
                                                                  {"f24", {"F24", ""}},
                                                                  {"f16", {"F16", ""}},
                                                                  {"f17", {"F17", ""}},
                                                                  {"f14", {"F14", ""}},
                                                                  {"f15", {"F15", ""}},
                                                                  {"f13", {"F13", ""}},
                                                                  {"f18", {"F18", ""}},
                                                                  {"f19", {"F19", ""}},
                                                                  {"f20", {"F20", ""}},
                                                                  {"f21", {"F21", ""}},
                                                                  {"f22", {"F22", ""}},
                                                                  {"slck", {"Sniper", ""}},
                                                                  {"prog1", {"Prog1", "Seek+"}},
                                                                  {"prog2", {"Prog2", "Seek-"}},
                                                                  {"prog3", {"G8", ""}},
                                                                  {"prog4", {"G7", ""}},
                                                                  {"prev", {"Prev", ""}},
                                                                  {"next", {"Next", ""}},
                                                                  {"pp", {"Play", ""}},
                                                                  {"volu", {"Vol+", ""}},
                                                                  {"vold", {"Vol-", ""}},
                                                                  {"mbck", {"G4", "Back"}},
                                                                  {"mfwd", {"G5", "Fwd"}}};
  return legends.value(key.toLower(), {key, QString()});
}

struct PhysicalSlotSpec {
  QString section;
  int row;
  int col;
  double width;
};

static const QHash<QString, PhysicalSlotSpec> PHYSICAL_KEYCHRON_V8_SLOTS = {
    // 4 Dedicated Programmable Keys (M1 - M4)
    {"calc", {"programmable", 0, 0, 2.0}},
    {"srch", {"programmable", 0, 1, 2.0}},
    {"micmute", {"programmable", 0, 1, 2.0}},
    {"file", {"programmable", 0, 2, 2.0}},
    {"mail", {"programmable", 0, 3, 2.0}},

    // Row 1: Esc, ` (º), 1..6 | 7..=, Backspace
    {"esc", {"main_left", 1, 0, 1.0}},
    {"`", {"main_left", 1, 1, 1.0}},
    {"1", {"main_left", 1, 2, 1.0}},
    {"2", {"main_left", 1, 3, 1.0}},
    {"3", {"main_left", 1, 4, 1.0}},
    {"4", {"main_left", 1, 5, 1.0}},
    {"5", {"main_left", 1, 6, 1.0}},
    {"6", {"main_left", 1, 7, 1.0}},
    {"7", {"main_right", 1, 0, 1.0}},
    {"8", {"main_right", 1, 1, 1.0}},
    {"9", {"main_right", 1, 2, 1.0}},
    {"0", {"main_right", 1, 3, 1.0}},
    {"-", {"main_right", 1, 4, 1.0}},
    {"=", {"main_right", 1, 5, 1.0}},
    {"⌫", {"main_right", 1, 6, 2.0}},
    {"bspc", {"main_right", 1, 6, 2.0}},

    // Row 2: Tab, Q..T | Y..}
    {"tab", {"main_left", 2, 0, 1.5}},
    {"q", {"main_left", 2, 1, 1.0}},
    {"w", {"main_left", 2, 2, 1.0}},
    {"e", {"main_left", 2, 3, 1.0}},
    {"r", {"main_left", 2, 4, 1.0}},
    {"t", {"main_left", 2, 5, 1.0}},
    {"y", {"main_right", 2, 0, 1.0}},
    {"u", {"main_right", 2, 1, 1.0}},
    {"i", {"main_right", 2, 2, 1.0}},
    {"o", {"main_right", 2, 3, 1.0}},
    {"p", {"main_right", 2, 4, 1.0}},
    {"{", {"main_right", 2, 5, 1.0}},
    {"}", {"main_right", 2, 6, 1.0}},

    // Row 3: Caps, A..G | H..\ , Enter
    {"caps", {"main_left", 3, 0, 1.75}},
    {"a", {"main_left", 3, 1, 1.0}},
    {"s", {"main_left", 3, 2, 1.0}},
    {"d", {"main_left", 3, 3, 1.0}},
    {"f", {"main_left", 3, 4, 1.0}},
    {"g", {"main_left", 3, 5, 1.0}},
    {"h", {"main_right", 3, 0, 1.0}},
    {"j", {"main_right", 3, 1, 1.0}},
    {"k", {"main_right", 3, 2, 1.0}},
    {"l", {"main_right", 3, 3, 1.0}},
    {";", {"main_right", 3, 4, 1.0}},
    {"'", {"main_right", 3, 5, 1.0}},
    {"\\", {"main_right", 3, 6, 1.0}},
    {"↩", {"main_right", 3, 7, 2.25}},
    {"ret", {"main_right", 3, 7, 2.25}},

    // Row 4: LShift, <, Z..B | N.. / , RShift, Up Arrow
    {"lsft", {"main_left", 4, 0, 1.25}},
    {"<", {"main_left", 4, 1, 1.0}},
    {"z", {"main_left", 4, 2, 1.0}},
    {"x", {"main_left", 4, 3, 1.0}},
    {"c", {"main_left", 4, 4, 1.0}},
    {"v", {"main_left", 4, 5, 1.0}},
    {"b", {"main_left", 4, 6, 1.0}},
    {"n", {"main_right", 4, 0, 1.0}},
    {"m", {"main_right", 4, 1, 1.0}},
    {",", {"main_right", 4, 2, 1.0}},
    {".", {"main_right", 4, 3, 1.0}},
    {"/", {"main_right", 4, 4, 1.0}},
    {"rsft", {"main_right", 4, 5, 1.75}},
    {"up", {"main_right", 4, 6, 1.0}},

    // Row 5: LMeta, LAlt, Space | Left, Down, Right Arrows
    {"lmet", {"main_left", 5, 0, 1.25}},
    {"lalt", {"main_left", 5, 1, 1.25}},
    {"spc", {"main_left", 5, 2, 2.5}},
    {"left", {"main_right", 5, 0, 1.0}},
    {"down", {"main_right", 5, 1, 1.0}},
    {"right", {"main_right", 5, 2, 1.0}}};

static const QStringList CANONICAL_V8_ORDER = {
    "esc",   "`",     "1",      "2",    "3",    "4",    "5",     "6",    "7",    "8",     "9",
    "0",     "-",     "=",      "⌫",    "tab",  "q",    "w",     "e",    "r",    "t",     "y",
    "u",     "i",     "o",      "p",    "{",    "}",    "caps",  "a",    "s",    "d",     "f",
    "g",     "h",     "j",      "k",    "l",    ";",    "'",     "\\",   "↩",    "lsft",  "<",
    "z",     "x",     "c",      "v",    "b",    "n",    "m",     ",",    ".",    "/",     "rsft",
    "lmet",  "lalt",  "spc",    "up",   "left", "down", "right", "f23",  "f24",  "f16",   "f17",
    "f14",   "f15",   "f13",    "f18",  "f19",  "f20",  "f21",   "f22",  "slck", "prog1", "prog2",
    "prog3", "prog4", "prev",   "next", "pp",   "volu", "vold",  "mbck", "mfwd", "calc",  "file",
    "mail",  "srch",  "micmute"};

QHash<int, LayoutSlot> buildV8MaxLayoutMap(const QStringList &defsrc) {
  QHash<int, LayoutSlot> slotMap;
  const QStringList keys = defsrc.isEmpty() ? CANONICAL_V8_ORDER : defsrc;

  int extraIndex = 0;
  for (int i = 0; i < keys.size(); ++i) {
    const QString key = keys[i].toLower();
    if (PHYSICAL_KEYCHRON_V8_SLOTS.contains(key)) {
      const auto spec = PHYSICAL_KEYCHRON_V8_SLOTS.value(key);
      slotMap.insert(i, {i, spec.section, spec.row, spec.col, spec.width});
    } else {
      const int r = extraIndex / 4;
      const int c = extraIndex % 4;
      slotMap.insert(i, {i, QStringLiteral("extras"), r, c, 2.0});
      ++extraIndex;
    }
  }

  return slotMap;
}

static QString capitalizeToken(QString str) {
  if (str.isEmpty())
    return str;
  str[0] = str[0].toUpper();
  return str;
}

static QString formatKeyToken(const QString &key) {
  const QString k = key.toLower().trimmed();
  if (k == QStringLiteral(";"))
    return QStringLiteral("Ñ");
  if (k == QStringLiteral("spc"))
    return QStringLiteral("Space");
  if (k == QStringLiteral("bspc") || k == QStringLiteral("⌫"))
    return QStringLiteral("Backspace");
  if (k == QStringLiteral("ret") || k == QStringLiteral("↩"))
    return QStringLiteral("Enter");
  if (k == QStringLiteral("lctl") || k == QStringLiteral("rctl"))
    return QStringLiteral("Ctrl");
  if (k == QStringLiteral("lsft") || k == QStringLiteral("rsft"))
    return QStringLiteral("Shift");
  if (k == QStringLiteral("lalt") || k == QStringLiteral("ralt") || k == QStringLiteral("altgr"))
    return QStringLiteral("Alt");
  if (k == QStringLiteral("lmet") || k == QStringLiteral("rmet"))
    return QStringLiteral("Super");
  if (k == QStringLiteral("esc"))
    return QStringLiteral("Esc");
  if (k == QStringLiteral("caps"))
    return QStringLiteral("Caps");
  if (k == QStringLiteral("del"))
    return QStringLiteral("Del");
  if (k == QStringLiteral("pageup"))
    return QStringLiteral("PgUp");
  if (k == QStringLiteral("pagedown"))
    return QStringLiteral("PgDn");
  if (k == QStringLiteral("volu") || k == QStringLiteral("Vol+"))
    return QStringLiteral("Vol+");
  if (k == QStringLiteral("vold") || k == QStringLiteral("Vol-"))
    return QStringLiteral("Vol-");
  if (k == QStringLiteral("mbck"))
    return QStringLiteral("Back");
  if (k == QStringLiteral("mfwd"))
    return QStringLiteral("Fwd");
  if (k.length() == 1)
    return k.toUpper();
  if (k.startsWith(QLatin1Char('f')) && k.length() > 1 && k.mid(1).toInt() > 0)
    return k.toUpper();
  return capitalizeToken(k);
}

static QString formatShortcutToken(const QString &raw) {
  QStringList parts = raw.split(QLatin1Char('-'), Qt::SkipEmptyParts);
  if (parts.size() <= 1)
    return raw;

  QStringList formatted;
  for (int i = 0; i < parts.size() - 1; ++i) {
    const QString mod = parts[i].toUpper();
    if (mod == QStringLiteral("C"))
      formatted.append(QStringLiteral("Ctrl"));
    else if (mod == QStringLiteral("S"))
      formatted.append(QStringLiteral("Shift"));
    else if (mod == QStringLiteral("A") || mod == QStringLiteral("RA"))
      formatted.append(QStringLiteral("Alt"));
    else if (mod == QStringLiteral("M"))
      formatted.append(QStringLiteral("Meta"));
    else
      formatted.append(mod);
  }
  formatted.append(formatKeyToken(parts.last()));
  return formatted.join(QLatin1Char('+'));
}

static QString formatSubAction(const QString &rawAct, const KanataConfig *config) {
  QString act = rawAct.trimmed();
  if (act.startsWith(QLatin1Char('@')) && config) {
    QString aliasName = act.mid(1);
    if (config->aliases.contains(aliasName)) {
      const QString expanded = config->aliases.value(aliasName).trimmed();
      if (expanded.startsWith(QLatin1Char('('))) {
        SExprParser sp(expanded);
        const QList<SExpr> sexprs = sp.parseAll();
        if (!sexprs.isEmpty() && sexprs[0].isList && !sexprs[0].listVal.isEmpty()) {
          const QString head = sexprs[0].listVal[0].stringVal;
          if (head.startsWith(QStringLiteral("layer-")) && sexprs[0].listVal.size() >= 2) {
            return capitalizeToken(sexprs[0].listVal[1].stringVal);
          }
          if (head.startsWith(QStringLiteral("macro")) && sexprs[0].listVal.size() >= 2) {
            return formatShortcutToken(sexprs[0].listVal[1].stringVal);
          }
        }
      }
      if (expanded.contains(QLatin1Char('-')) && !expanded.contains(QLatin1Char(' '))) {
        return formatShortcutToken(expanded);
      }
    }
    return capitalizeToken(aliasName.replace(QLatin1Char('_'), QLatin1Char(' ')));
  }

  if (act.startsWith(QLatin1Char('('))) {
    SExprParser sp(act);
    const QList<SExpr> sexprs = sp.parseAll();
    if (!sexprs.isEmpty() && sexprs[0].isList && !sexprs[0].listVal.isEmpty()) {
      const QString head = sexprs[0].listVal[0].stringVal;
      if (head.startsWith(QStringLiteral("layer-")) && sexprs[0].listVal.size() >= 2) {
        return capitalizeToken(sexprs[0].listVal[1].stringVal);
      }
      if (head == QStringLiteral("multi") && sexprs[0].listVal.size() >= 3) {
        return QStringLiteral("%1 + %2").arg(
            formatSubAction(sexprToString(sexprs[0].listVal[1]), config),
            formatSubAction(sexprToString(sexprs[0].listVal[2]), config));
      }
      if (head.startsWith(QStringLiteral("macro")) && sexprs[0].listVal.size() >= 2) {
        return formatShortcutToken(sexprs[0].listVal[1].stringVal);
      }
    }
  }

  if (act.contains(QLatin1Char('-')) && !act.contains(QLatin1Char(' '))) {
    return formatShortcutToken(act);
  }
  return formatKeyToken(act);
}

static QString extractCommandSummary(const QString &rawCmd) {
  static const QRegularExpression quoteRegex(QStringLiteral("['\"]([^'\"]+)['\"]"));
  auto m = quoteRegex.match(rawCmd);
  QString target = m.hasMatch() ? m.captured(1) : rawCmd;

  if (target.contains(QStringLiteral("invokeShortcut"))) {
    QString shortcut =
        target.section(QLatin1Char(' '), -1).remove(QLatin1Char('\'')).remove(QLatin1Char('"'));
    return capitalizeToken(shortcut.replace(QLatin1Char('_'), QLatin1Char(' ')));
  }

  QString filePart = target.trimmed();
  if (filePart.endsWith(QLatin1Char('&'))) {
    filePart.chop(1);
    filePart = filePart.trimmed();
  }
  QString prog = filePart.section(QLatin1Char('/'), -1);
  prog = prog.section(QLatin1Char('.'), 0, 0);
  return capitalizeToken(
      prog.replace(QLatin1Char('_'), QLatin1Char(' ')).replace(QLatin1Char('-'), QLatin1Char(' ')));
}

ActionPresentation getActionPresentation(const KeyDefinition &keyDef, const QString &layerName,
                                         const KanataConfig *config) {
  const QString rawAct = keyDef.actionRaw.trimmed();
  QString cleanToken = rawAct;
  if (cleanToken.startsWith(QLatin1Char('@'))) {
    cleanToken.remove(0, 1);
  }

  QString rawDef = keyDef.resolvedAction;
  const int arrowPos = rawDef.indexOf(QStringLiteral(" -> "));
  if (arrowPos != -1) {
    rawDef = rawDef.mid(arrowPos + 4);
  }
  rawDef = rawDef.trimmed();

  QStringList notes;
  if (!keyDef.aliasComment.isEmpty()) {
    notes.append(keyDef.aliasComment);
  }
  if (!keyDef.comment.isEmpty()) {
    QString cleanCom = keyDef.comment.trimmed();
    while (cleanCom.startsWith(QLatin1Char(';')) || cleanCom.startsWith(QLatin1Char(' '))) {
      cleanCom.remove(0, 1);
    }
    static const QRegularExpression regCom(QStringLiteral("^\\[\\d+\\]\\s*\\w+\\s*\\((.*)\\)$"));
    auto match = regCom.match(cleanCom);
    if (match.hasMatch()) {
      cleanCom = match.captured(1).trimmed();
    }
    if (!cleanCom.isEmpty() && !notes.contains(cleanCom)) {
      notes.append(cleanCom);
    }
  }

  // 1. Transparent
  if (rawAct == QStringLiteral("_") || rawAct == QStringLiteral("‗") ||
      rawAct == QStringLiteral("≝") || rawAct == QStringLiteral("trans")) {
    return {QString(),
            QStringLiteral("TRANSPARENT"),
            CommonUi::themeColor(CommonUi::ColorRole::SecondaryText).name(),
            true,
            false,
            false,
            QStringLiteral("Transparent (inherits base action)"),
            {{"Behavior", QStringLiteral("Passes input through to underlying layer or base key")}},
            notes,
            QStringLiteral("_")};
  }

  // 2. Disabled / NoOp
  if (rawAct == QStringLiteral("XX") || rawAct == QStringLiteral("✗") ||
      rawAct == QStringLiteral("∅") || rawAct == QStringLiteral("•") ||
      rawAct == QStringLiteral("none")) {
    return {QString(),
            QStringLiteral("DISABLED"),
            CommonUi::themeColor(CommonUi::ColorRole::DimText).name(),
            false,
            true,
            false,
            QStringLiteral("Disabled (No-Op)"),
            {{"Behavior", QStringLiteral("Key is blocked on this layer")}},
            notes,
            QStringLiteral("XX")};
  }

  // 3. Passthrough
  const bool isSameKey = rawAct.compare(keyDef.srcName, Qt::CaseInsensitive) == 0;
  const bool isBasePassthru =
      (layerName == QStringLiteral("base")) &&
      (isSameKey || (rawAct == QStringLiteral("`") && keyDef.srcName == QStringLiteral("`")) ||
       (rawAct == QStringLiteral("esc") && keyDef.srcName == QStringLiteral("esc")) ||
       (rawAct == QStringLiteral("tab") && keyDef.srcName == QStringLiteral("tab")) ||
       (rawAct == QStringLiteral("spc") && keyDef.srcName == QStringLiteral("spc")));

  if (isSameKey || isBasePassthru) {
    return {
        QString(),
        QStringLiteral("DEFAULT"),
        CommonUi::themeColor(CommonUi::ColorRole::SecondaryText).name(),
        false,
        false,
        true,
        QStringLiteral("Sends native %1").arg(keyDef.srcName.toUpper()),
        {{"Output",
          QStringLiteral("Sends standard native '%1' key event").arg(keyDef.srcName.toUpper())}},
        notes,
        rawAct};
  }

  // 4. Parse resolved S-Expression AST
  SExprParser sexprParser(rawDef);
  const QList<SExpr> parsedExprs = sexprParser.parseAll();

  if (!parsedExprs.isEmpty() && parsedExprs[0].isList && !parsedExprs[0].listVal.isEmpty()) {
    const SExpr &expr = parsedExprs[0];
    const QString head = expr.listVal[0].stringVal.toLower();

    // 4a. Tap-Hold Family
    if (head.startsWith(QStringLiteral("tap-hold")) || head == QStringLiteral("homerowmod")) {
      QString tapTime, holdTime, tapAct, holdAct;
      if (head == QStringLiteral("tap-hold-release-timeout") && expr.listVal.size() >= 5) {
        tapTime = sexprToString(expr.listVal[1]);
        holdTime = sexprToString(expr.listVal[2]);
        tapAct = sexprToString(expr.listVal[3]);
        holdAct = sexprToString(expr.listVal[4]);
      } else if (expr.listVal.size() >= 5) {
        tapTime = sexprToString(expr.listVal[1]);
        holdTime = sexprToString(expr.listVal[2]);
        tapAct = sexprToString(expr.listVal[3]);
        holdAct = sexprToString(expr.listVal[4]);
      }

      const QString tapFmt = formatSubAction(tapAct, config);
      const QString holdFmt = formatSubAction(holdAct, config);
      const QString label = QStringLiteral("%1 / %2").arg(tapFmt, holdFmt);

      QList<QPair<QString, QString>> breakdown = {
          {QStringLiteral("Tap"), tapAct},
          {QStringLiteral("Hold"), holdAct},
          {QStringLiteral("Timing"),
           QStringLiteral("%1ms tap / %2ms hold").arg(tapTime, holdTime)}};
      for (int i = 5; i < expr.listVal.size(); ++i) {
        breakdown.append({QStringLiteral("Option %1").arg(i - 4), sexprToString(expr.listVal[i])});
      }

      return {label,
              QStringLiteral("TAP-HOLD"),
              CommonUi::themeColor(CommonUi::ColorRole::Success).name(),
              false,
              false,
              false,
              label,
              breakdown,
              notes,
              rawDef};
    }

    // 4b. Layer navigation
    if (head.startsWith(QStringLiteral("layer-")) && expr.listVal.size() >= 2) {
      const QString targetLayer = expr.listVal[1].stringVal;
      const QString label = QStringLiteral("→ %1").arg(capitalizeToken(targetLayer));
      return {label,
              QStringLiteral("LAYER"),
              CommonUi::themeColor(CommonUi::ColorRole::Violet).name(),
              false,
              false,
              false,
              QStringLiteral("Switches to layer %1").arg(targetLayer),
              {{QStringLiteral("Action"), head}, {QStringLiteral("Target Layer"), targetLayer}},
              notes,
              rawDef};
    }

    // 4c. Commands
    if (head == QStringLiteral("cmd")) {
      QString cmdContent;
      for (int i = 1; i < expr.listVal.size(); ++i) {
        if (!cmdContent.isEmpty())
          cmdContent += QLatin1Char(' ');
        cmdContent += expr.listVal[i].stringVal;
      }
      const QString summary = extractCommandSummary(cmdContent);
      return {summary,
              QStringLiteral("COMMAND"),
              CommonUi::themeColor(CommonUi::ColorRole::Error).name(),
              false,
              false,
              false,
              cmdContent,
              {{QStringLiteral("Command"), cmdContent}},
              notes,
              rawDef};
    }

    // 4d. Multi
    if (head == QStringLiteral("multi") && expr.listVal.size() >= 2) {
      QList<QPair<QString, QString>> breakdown;
      QString label;
      for (int i = 1; i < expr.listVal.size(); ++i) {
        const QString part = sexprToString(expr.listVal[i]);
        breakdown.append({QStringLiteral("Step %1").arg(i), part});
        const QString subFmt = formatSubAction(part, config);
        if (label.isEmpty())
          label = subFmt;
        else if (i == 2)
          label += QStringLiteral(" + ") + subFmt;
      }
      return {label.isEmpty() ? QStringLiteral("Multi") : label,
              QStringLiteral("MULTI"),
              CommonUi::themeColor(CommonUi::ColorRole::Rose).name(),
              false,
              false,
              false,
              label,
              breakdown,
              notes,
              rawDef};
    }

    // 4e. Conditionals / Switch
    if (head == QStringLiteral("switch")) {
      QList<QPair<QString, QString>> breakdown;
      for (int i = 1; i < expr.listVal.size(); ++i) {
        const auto &clause = expr.listVal[i];
        if (clause.isList && clause.listVal.size() >= 2) {
          const QString cond = sexprToString(clause.listVal[0]);
          const QString res = sexprToString(clause.listVal[1]);
          breakdown.append(
              {cond.isEmpty() || cond == QStringLiteral("()") ? QStringLiteral("Default") : cond,
               res});
        }
      }
      return {cleanToken.replace(QLatin1Char('_'), QLatin1Char(' ')),
              QStringLiteral("SWITCH"),
              CommonUi::themeColor(CommonUi::ColorRole::Orange).name(),
              false,
              false,
              false,
              QStringLiteral("Conditional dynamic switch"),
              breakdown,
              notes,
              rawDef};
    }

    // 4f. Macros
    if (head.startsWith(QStringLiteral("macro"))) {
      return {cleanToken.replace(QLatin1Char('_'), QLatin1Char(' ')),
              QStringLiteral("MACRO"),
              CommonUi::themeColor(CommonUi::ColorRole::Warning).name(),
              false,
              false,
              false,
              rawDef,
              {{QStringLiteral("Type"), head}, {QStringLiteral("Sequence"), rawDef}},
              notes,
              rawDef};
    }
  }

  // 5. Function Keys: f1..f24
  if (cleanToken.startsWith(QLatin1Char('f')) && cleanToken.length() > 1 &&
      cleanToken.mid(1).toInt() > 0) {
    const QString fName = cleanToken.toUpper();
    return {fName,
            QStringLiteral("FUNCTION"),
            CommonUi::themeColor(CommonUi::ColorRole::Accent).name(),
            false,
            false,
            false,
            QStringLiteral("Sends %1").arg(fName),
            {{"Output", fName}},
            notes,
            rawDef};
  }

  // 6. Shortcuts (e.g. C-w, M-v, RA-tab, C-M-r)
  if (rawAct.contains(QLatin1Char('-')) && !rawAct.contains(QLatin1Char(' '))) {
    const QString sc = formatShortcutToken(rawAct);
    return {sc,
            QStringLiteral("SHORTCUT"),
            CommonUi::themeColor(CommonUi::ColorRole::Accent).name(),
            false,
            false,
            false,
            sc,
            {{"Shortcut", rawAct}},
            notes,
            rawDef};
  }

  // 7. Modifiers & Key primitives
  static const QHash<QString, QString> PRIMITIVE_LABELS = {
      {"volu", "Vol+"},      {"vold", "Vol-"}, {"pp", "Play"},  {"prev", "Prev"},
      {"next", "Next"},      {"mbck", "Back"}, {"mfwd", "Fwd"}, {"pageup", "PgUp"},
      {"pagedown", "PgDn"},  {"home", "Home"}, {"end", "End"},  {"del", "Del"},
      {"bspc", "Backspace"}, {"ret", "Enter"}, {"spc", "Space"}};
  if (PRIMITIVE_LABELS.contains(cleanToken.toLower())) {
    const QString lbl = PRIMITIVE_LABELS.value(cleanToken.toLower());
    return {lbl,
            QStringLiteral("ACTION"),
            CommonUi::themeColor(CommonUi::ColorRole::Accent).name(),
            false,
            false,
            false,
            lbl,
            {{"Action", rawAct}},
            notes,
            rawDef};
  }

  // 8. Generic dynamic fallback
  const QString fallback = cleanToken.replace(QLatin1Char('_'), QLatin1Char(' '));
  const QString shortFallback =
      (fallback.length() > 12) ? fallback.left(12) + QString::fromUtf8("…") : fallback;
  return {shortFallback,
          categoryToString(keyDef.category).toUpper().replace(QLatin1Char('_'), QLatin1Char(' ')),
          CommonUi::themeColor(CommonUi::ColorRole::Orange).name(),
          false,
          false,
          false,
          fallback,
          {{"Action", rawAct}},
          notes,
          rawDef};
}
