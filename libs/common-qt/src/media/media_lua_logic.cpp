#include "media_lua_logic.h"

#include <common-qt/prelude.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
}

void initializeMediaLuaResource() {
  Q_INIT_RESOURCE(media_lua_logic);
}

namespace {

class Runtime {
public:
  Runtime() {
    initializeMediaLuaResource();
    m_state = luaL_newstate();
    if (!m_state) {
      return;
    }
    luaL_openlibs(m_state);

    QFile sourceFile(QStringLiteral(":/common-qt/media/mymedia_media_logic.lua"));
    if (!sourceFile.open(QIODevice::ReadOnly)) {
      warn(QStringLiteral("could not read the bundled media logic"));
      return;
    }
    const QByteArray source = sourceFile.readAll();
    if (luaL_loadbuffer(m_state, source.constData(), static_cast<size_t>(source.size()),
                        "mymedia_media_logic.lua") != 0 ||
        lua_pcall(m_state, 0, 1, 0) != 0 || !lua_istable(m_state, -1)) {
      warn(luaError());
      lua_settop(m_state, 0);
      return;
    }
    m_moduleRef = luaL_ref(m_state, LUA_REGISTRYINDEX);
  }

  ~Runtime() {
    if (m_state) {
      lua_close(m_state);
    }
  }

  Runtime(const Runtime &) = delete;
  Runtime &operator=(const Runtime &) = delete;

  lua_State *state() { return m_state; }
  bool isReady() const { return m_state && m_moduleRef != LUA_NOREF; }

  bool beginCall(const char *name) {
    if (!isReady()) {
      return false;
    }
    lua_settop(m_state, 0);
    lua_rawgeti(m_state, LUA_REGISTRYINDEX, m_moduleRef);
    lua_getfield(m_state, -1, name);
    lua_remove(m_state, -2);
    if (!lua_isfunction(m_state, -1)) {
      lua_settop(m_state, 0);
      warn(QStringLiteral("media logic function is missing: %1").arg(QString::fromLatin1(name)));
      return false;
    }
    return true;
  }

  bool finishCall(int argumentCount, int resultCount) {
    if (lua_pcall(m_state, argumentCount, resultCount, 0) == 0) {
      return true;
    }
    warn(luaError());
    lua_settop(m_state, 0);
    return false;
  }

  void pushString(const QString &value) {
    const QByteArray encoded = value.toUtf8();
    lua_pushlstring(m_state, encoded.constData(), static_cast<size_t>(encoded.size()));
  }

  void pushStringList(const QStringList &values) {
    lua_createtable(m_state, values.size(), 0);
    int index = 1;
    for (const QString &value : values) {
      pushString(value);
      lua_rawseti(m_state, -2, index++);
    }
  }

  void pushChapters(const QList<CommonUi::MediaChapter> &chapters) {
    lua_createtable(m_state, chapters.size(), 0);
    int index = 1;
    for (const CommonUi::MediaChapter &chapter : chapters) {
      lua_createtable(m_state, 0, 3);
      lua_pushnumber(m_state, chapter.startSeconds);
      lua_setfield(m_state, -2, "start");
      lua_pushnumber(m_state, chapter.endSeconds);
      lua_setfield(m_state, -2, "finish");
      pushString(chapter.title);
      lua_setfield(m_state, -2, "title");
      lua_rawseti(m_state, -2, index++);
    }
  }

  void clear() { lua_settop(m_state, 0); }

private:
  QString luaError() const {
    const char *message = m_state ? lua_tostring(m_state, -1) : nullptr;
    return message ? QString::fromUtf8(message) : QStringLiteral("unknown Lua error");
  }

  void warn(const QString &message) const {
    qWarning().noquote() << QStringLiteral("common-qt media Lua: %1").arg(message);
  }

  lua_State *m_state = nullptr;
  int m_moduleRef = LUA_NOREF;
};

Runtime &runtime() {
  static thread_local Runtime instance;
  return instance;
}

QString luaString(lua_State *state, int index) {
  size_t size = 0;
  const char *value = lua_tolstring(state, index, &size);
  return value ? QString::fromUtf8(value, static_cast<int>(size)) : QString();
}

} // namespace

namespace CommonUi::MediaLuaLogic {

SeasonEpisode parseSeasonEpisode(const QString &fileName, const QStringList &parentFolders) {
  SeasonEpisode result;
  Runtime &lua = runtime();
  if (!lua.beginCall("parseSeasonEpisode")) return result;
  lua.pushString(fileName);
  lua.pushStringList(parentFolders);
  if (!lua.finishCall(2, 2)) return result;
  result.season = static_cast<int>(lua_tointeger(lua.state(), -2));
  result.episode = static_cast<int>(lua_tointeger(lua.state(), -1));
  lua.clear();
  return result;
}

QString showTitlePrefix(const QString &baseName) {
  Runtime &lua = runtime();
  if (!lua.beginCall("showTitlePrefix")) return {};
  lua.pushString(baseName);
  if (!lua.finishCall(1, 1)) return {};
  const QString result = luaString(lua.state(), -1);
  lua.clear();
  return result;
}

bool isMediaFile(const QString &fileName) {
  Runtime &lua = runtime();
  if (!lua.beginCall("isMediaFile")) return false;
  lua.pushString(fileName);
  if (!lua.finishCall(1, 1)) return false;
  const bool result = lua_toboolean(lua.state(), -1) != 0;
  lua.clear();
  return result;
}

std::optional<int> releaseEpisodeNumber(const QString &fileName) {
  const QFileInfo info(fileName);
  Runtime &lua = runtime();
  if (!lua.beginCall("releaseEpisodeNumber")) return std::nullopt;
  lua.pushString(info.fileName());
  lua.pushString(info.completeBaseName());
  if (!lua.finishCall(2, 1)) return std::nullopt;
  const std::optional<int> result = lua_isnumber(lua.state(), -1)
                                        ? std::optional<int>(static_cast<int>(lua_tointeger(
                                              lua.state(), -1)))
                                        : std::nullopt;
  lua.clear();
  return result;
}

QString findNextEpisode(const QString &currentPath, const QStringList &parentFolders,
                        const QStringList &candidates) {
  Runtime &lua = runtime();
  if (!lua.beginCall("findNextEpisode")) return {};
  lua.pushString(currentPath);
  lua.pushStringList(parentFolders);
  lua.pushStringList(candidates);
  if (!lua.finishCall(3, 1)) return {};
  const QString result = luaString(lua.state(), -1);
  lua.clear();
  return result;
}

bool isCreditsChapterTitle(const QString &title) {
  Runtime &lua = runtime();
  if (!lua.beginCall("isCreditsChapterTitle")) return false;
  lua.pushString(title);
  if (!lua.finishCall(1, 1)) return false;
  const bool result = lua_toboolean(lua.state(), -1) != 0;
  lua.clear();
  return result;
}

bool isInsideCreditsChapter(const QList<MediaChapter> &chapters, double positionSeconds) {
  Runtime &lua = runtime();
  if (!lua.beginCall("isInsideCreditsChapter")) return false;
  lua.pushChapters(chapters);
  lua_pushnumber(lua.state(), positionSeconds);
  if (!lua.finishCall(2, 1)) return false;
  const bool result = lua_toboolean(lua.state(), -1) != 0;
  lua.clear();
  return result;
}

bool isInsideShortFinalChapter(const QList<MediaChapter> &chapters, double positionSeconds) {
  Runtime &lua = runtime();
  if (!lua.beginCall("isInsideShortFinalChapter")) return false;
  lua.pushChapters(chapters);
  lua_pushnumber(lua.state(), positionSeconds);
  if (!lua.finishCall(2, 1)) return false;
  const bool result = lua_toboolean(lua.state(), -1) != 0;
  lua.clear();
  return result;
}

} // namespace CommonUi::MediaLuaLogic
