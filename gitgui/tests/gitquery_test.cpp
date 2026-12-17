#include "gitquery.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <unistd.h>

#include <memory>

namespace {

bool writeBytesAt(const QString &fullPath, const QByteArray &content) {
  QDir().mkpath(QFileInfo(fullPath).absolutePath());
  QFile file(fullPath);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
         file.write(content) == content.size();
}

QByteArray readBytesAt(const QString &fullPath) {
  QFile file(fullPath);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool runGitAt(const QString &repoPath, const QStringList &args) {
  QProcess proc;
  QStringList allArgs = {QStringLiteral("-C"), repoPath};
  allArgs.append(args);
  proc.start(QStringLiteral("git"), allArgs);
  if (!proc.waitForStarted(5000) || !proc.waitForFinished(15000)) {
    return false;
  }
  return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}

bool initRepo(const QString &repoPath) {
  return runGitAt(repoPath, {QStringLiteral("init"), QStringLiteral("--initial-branch=main")}) &&
         runGitAt(repoPath, {QStringLiteral("config"), QStringLiteral("user.name"),
                             QStringLiteral("Test User")}) &&
         runGitAt(repoPath, {QStringLiteral("config"), QStringLiteral("user.email"),
                             QStringLiteral("test@example.com")});
}

int countOccurrences(const QString &haystack, const QString &needle) {
  int count = 0;
  for (int index = haystack.indexOf(needle); index >= 0;
       index = haystack.indexOf(needle, index + needle.size())) {
    ++count;
  }
  return count;
}

} // namespace

/// Tests Git query parsing, matching, history searches, and diff construction without widgets.
class GitQueryTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void formatsPathspecCorrectly();
  void globPatternsMatchRootAndNestedFiles();
  void parsesSearchFieldFilters();
  void globHighlightTermsIgnoreWildcardsAndSeparators();
  void searchesCommitMessagesAndDiffs();
  void defaultPatternFindsRootLevelFiles();
  void findsGitRepositoryRoot();
  void searchesHistoricalAndDeletedFiles();
  void retrievesDeletedFileContent();
  void retrievesDiffOfFile();
  void retrievesCombinedDiffOfAdjacentCommits();
  void groupsItemsByCommit();
  void pathFilteredCommitGroupsKeepAllFiles();
  void commitDiffOmitsTheCommitMessage();
  void dateAndDiffFiltersWork();
  void pathMatchesWildcardsLikeGitPathspec();
  void findsNonAsciiAndSpecialFileNames();
  void showsRenamesAsRenamesInSingleCommitDiff();
  void workingTreeDeletedRenameFallsBackToOldPath();
  void untrackedDirectorySymlinkDiffShowsTheLinkTarget();
  void unstagedRenameShowsOneDiff();
  void combinedDiffKeepsFilteredSelectionToItsOwnCommits();
  void combinedDiffOfSeparateBranchesShowsEachCommit();

private:
  std::unique_ptr<QTemporaryDir> m_tempDir;
  QString m_repoDir;
};

void GitQueryTest::initTestCase() {
  m_tempDir = std::make_unique<QTemporaryDir>();
  QVERIFY(m_tempDir->isValid());
  m_repoDir = m_tempDir->path();

  QVERIFY(initRepo(m_repoDir));
  QVERIFY(writeBytesAt(m_repoDir + QStringLiteral("/bin/ql_osd_renderer.py"),
                       "def render_ql():\n    return 'ql_osd'\n"));
  QVERIFY(writeBytesAt(m_repoDir + QStringLiteral("/bin/mic_osd_renderer.py"),
                       "def render_mic():\n    return 'mic_osd'\n"));
  QVERIFY(writeBytesAt(m_repoDir + QStringLiteral("/src/main.rs"),
                       "fn main() { println!(\"hello\"); }\n"));
  QVERIFY(runGitAt(m_repoDir, {QStringLiteral("add"), QStringLiteral(".")}));
  QVERIFY(runGitAt(m_repoDir, {QStringLiteral("commit"), QStringLiteral("-m"),
                               QStringLiteral("Initial commit adding osd renderers")}));

  QVERIFY(writeBytesAt(m_repoDir + QStringLiteral("/bin/ql_osd_renderer.py"),
                       "def render_ql():\n    print('updated')\n    return 'ql_osd'\n"));
  QVERIFY(runGitAt(m_repoDir, {QStringLiteral("add"),
                               QStringLiteral("bin/ql_osd_renderer.py")}));
  QVERIFY(runGitAt(m_repoDir, {QStringLiteral("commit"), QStringLiteral("-m"),
                               QStringLiteral("Update ql osd renderer")}));

  QVERIFY(QFile::remove(m_repoDir + QStringLiteral("/bin/ql_osd_renderer.py")));
  QVERIFY(writeBytesAt(m_repoDir + QStringLiteral("/bin/app-watcher.sh"),
                       "#!/bin/sh\necho ok\n"));
  QVERIFY(runGitAt(m_repoDir, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(m_repoDir, {QStringLiteral("commit"), QStringLiteral("-m"),
                               QStringLiteral("Remove ql_osd_renderer and add app-watcher")}));
}

void GitQueryTest::formatsPathspecCorrectly() {
  const struct {
    const char *input;
    const char *expected;
  } cases[] = {
      {"", "*"}, {"osd", "*osd*"}, {"**/*osd*.py", "*osd*.py"}, {"**/*", "*"}, {"*.rs", "*.rs"}};
  for (const auto &c : cases) {
    QCOMPARE(GitQuery::formatPathspec(QString::fromUtf8(c.input)), QString::fromUtf8(c.expected));
  }
}

void GitQueryTest::globPatternsMatchRootAndNestedFiles() {
  const struct {
    const char *path;
    const char *pattern;
    bool match;
  } cases[] = {{"README.md", "**/*", true},           {"src/main.rs", "**/*", true},
               {"a/b/c/osd.py", "**/*osd*.py", true}, {"osd.py", "**/*osd*.py", true},
               {"src/main.rs", "**/*.py", false},     {"src/main.rs", "", true}};
  for (const auto &c : cases) {
    QCOMPARE(GitQuery::pathMatchesPattern(QString::fromUtf8(c.path), QString::fromUtf8(c.pattern)),
             c.match);
  }
}

void GitQueryTest::parsesSearchFieldFilters() {
  GitSearchQuery plain = GitQuery::parseSearchQuery(QStringLiteral("  **/*osd*.py  "));
  QCOMPARE(plain.pathGlob, QStringLiteral("**/*osd*.py"));
  QVERIFY(plain.messageTerms.isEmpty());
  QVERIFY(plain.diffTerms.isEmpty());
  QVERIFY(plain.matchesWorkingTree());

  const GitSearchQuery both = GitQuery::parseSearchQuery(
      QStringLiteral("repo:gitgui message:fix Diff:nullptr src/**/*.cpp message:Later"));
  QCOMPARE(both.pathGlob, QStringLiteral("src/**/*.cpp"));
  QCOMPARE(both.repositoryTerms, QStringList({QStringLiteral("gitgui")}));
  QCOMPARE(both.messageTerms, QStringList({QStringLiteral("fix"), QStringLiteral("Later")}));
  QCOMPARE(both.diffTerms, QStringList({QStringLiteral("nullptr")}));
  QVERIFY(both.matchesRepository(QStringLiteral("/home/projects/GitGUI")));
  QVERIFY(!both.matchesRepository(QStringLiteral("/home/projects/dotfiles")));
  // A message/diff constraint cannot match an uncommitted row.
  QVERIFY(!both.matchesWorkingTree());

  // A field with no value constrains nothing and does not become a path.
  const GitSearchQuery emptyFields =
      GitQuery::parseSearchQuery(QStringLiteral("message: diff:"));
  QCOMPARE(emptyFields.pathGlob, QStringLiteral("**/*"));
  QVERIFY(emptyFields.messageTerms.isEmpty());
  QVERIFY(emptyFields.diffTerms.isEmpty());

  // An empty field narrows to committed rows but still matches every path.
  const GitSearchQuery onlyFilter =
      GitQuery::parseSearchQuery(QStringLiteral("diff:needle"));
  QCOMPARE(onlyFilter.pathGlob, QStringLiteral("**/*"));
  QCOMPARE(onlyFilter.diffTerms, QStringList({QStringLiteral("needle")}));
}

void GitQueryTest::globHighlightTermsIgnoreWildcardsAndSeparators() {
  // The default glob and a plain extension glob must never paint "/".
  QVERIFY(GitQuery::pathHighlightTerms(QStringLiteral("**/*")).isEmpty());
  QCOMPARE(GitQuery::pathHighlightTerms(QStringLiteral("**/*.json")),
           QStringList{QStringLiteral(".json")});

  // Wildcards split the term; directory separators only trim its edges.
  QCOMPARE(GitQuery::pathHighlightTerms(QStringLiteral("src/**/*osd*.py")),
           (QStringList{QStringLiteral("src"), QStringLiteral("osd"), QStringLiteral(".py")}));
  QCOMPARE(GitQuery::pathHighlightTerms(QStringLiteral("a/b*.txt")),
           (QStringList{QStringLiteral("a/b"), QStringLiteral(".txt")}));
  // A character class is glob syntax in full, not the letters inside it.
  QCOMPARE(GitQuery::pathHighlightTerms(QStringLiteral("file[0-9].txt")),
           (QStringList{QStringLiteral("file"), QStringLiteral(".txt")}));
}

void GitQueryTest::searchesCommitMessagesAndDiffs() {
  QString error;
  GitSearchQuery messageQuery;
  messageQuery.pathGlob = QStringLiteral("**/*");
  messageQuery.messageTerms = {QStringLiteral("update ql OSD")};
  const QList<GitItem> messageHits = GitQuery::searchFiles(
      m_repoDir, messageQuery, QString(), QString(), QString(), 0, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(messageHits.size(), 1);
  QCOMPARE(messageHits.first().commitSubject, QStringLiteral("Update ql osd renderer"));
  QCOMPARE(messageHits.first().filePath, QStringLiteral("bin/ql_osd_renderer.py"));

  // Every message term has to match: a term from another commit finds nothing.
  GitSearchQuery conflicting = messageQuery;
  conflicting.messageTerms = {QStringLiteral("update ql"), QStringLiteral("initial commit")};
  error.clear();
  QVERIFY(GitQuery::searchFiles(m_repoDir, conflicting, QString(), QString(), QString(), 0,
                                &error)
              .isEmpty());
  QVERIFY2(error.isEmpty(), qPrintable(error));

  // `diff:` searches the changed lines, not the message: "hello" only occurs
  // in the first commit's added src/main.rs, which its message never mentions.
  GitSearchQuery diffQuery;
  diffQuery.pathGlob = QStringLiteral("**/*");
  diffQuery.diffTerms = {QStringLiteral("HELLO")};
  error.clear();
  const QList<GitItem> diffHits =
      GitQuery::searchFiles(m_repoDir, diffQuery, QString(), QString(), QString(), 0, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(diffHits.size(), 1);
  QCOMPARE(diffHits.first().commitSubject, QStringLiteral("Initial commit adding osd renderers"));
  QCOMPARE(diffHits.first().filePath, QStringLiteral("src/main.rs"));

  // The path glob still narrows a filtered search.
  diffQuery.pathGlob = QStringLiteral("**/*.py");
  error.clear();
  QVERIFY(
      GitQuery::searchFiles(m_repoDir, diffQuery, QString(), QString(), QString(), 0, &error)
          .isEmpty());
  QVERIFY2(error.isEmpty(), qPrintable(error));
}

void GitQueryTest::defaultPatternFindsRootLevelFiles() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(runGitAt(repo, {QStringLiteral("init"), QStringLiteral("--initial-branch=main")}));
  QVERIFY(runGitAt(
      repo, {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test User")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("config"), QStringLiteral("user.email"),
                          QStringLiteral("test@example.com")}));
  QFile rootFile(repo + QStringLiteral("/README.md"));
  QVERIFY(rootFile.open(QIODevice::WriteOnly));
  rootFile.write("root level\n");
  rootFile.close();
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("README.md")}));
  QVERIFY(runGitAt(repo,
                   {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("root file")}));

  // The app's default search pattern is "**/*": it has to find a file at the
  // repository root, which git's own pathspec matching used to skip.
  QString error;
  const QList<GitItem> items = GitQuery::searchFiles(repo, QStringLiteral("**/*"), QString(),
                                                     QString(), QString(), 0, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(items.size(), 1);
  QCOMPARE(items.first().filePath, QStringLiteral("README.md"));
}

void GitQueryTest::findsGitRepositoryRoot() {
  const QString subDir = m_repoDir + QStringLiteral("/bin");
  QCOMPARE(GitQuery::findRepositoryRoot(subDir), m_repoDir);
  QCOMPARE(GitQuery::findRepositoryRoot(m_repoDir), m_repoDir);

  QTemporaryDir emptyDir;
  QVERIFY(emptyDir.isValid());
  QVERIFY(GitQuery::findRepositoryRoot(emptyDir.path()).isEmpty());
}

void GitQueryTest::searchesHistoricalAndDeletedFiles() {
  QString error;
  const QList<GitItem> items = GitQuery::searchFiles(m_repoDir, QStringLiteral("**/*osd*.py"),
                                                     QString(), QString(), QString(), 500, &error);

  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(!items.isEmpty());

  bool foundDeleted = false;
  bool foundModified = false;
  bool foundAdded = false;

  for (const GitItem &item : items) {
    QVERIFY(item.commitTimestamp.isValid());
    QCOMPARE(item.commitTimestamp.timeSpec(), Qt::UTC);
    if (item.filePath == QStringLiteral("bin/ql_osd_renderer.py") && item.isDeleted()) {
      foundDeleted = true;
      QCOMPARE(item.statusText(), QStringLiteral("DELETED"));
    }
    if (item.filePath == QStringLiteral("bin/ql_osd_renderer.py") && item.isModified()) {
      foundModified = true;
    }
    if (item.filePath == QStringLiteral("bin/mic_osd_renderer.py") && item.isAdded()) {
      foundAdded = true;
    }
  }

  QVERIFY(foundDeleted);
  QVERIFY(foundModified);
  QVERIFY(foundAdded);
}

void GitQueryTest::retrievesDeletedFileContent() {
  const QList<GitItem> items = GitQuery::searchFiles(
      m_repoDir, QStringLiteral("bin/ql_osd_renderer.py"), QStringLiteral("D"));

  QVERIFY(!items.isEmpty());
  const GitItem &deletedItem = items.first();
  QVERIFY(deletedItem.isDeleted());

  QString error;
  const QString content = GitQuery::getFileContent(m_repoDir, deletedItem, &error);

  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(!content.isEmpty());
  QVERIFY(content.contains(QStringLiteral("def render_ql()")));
  QVERIFY(content.contains(QStringLiteral("updated")));
}

void GitQueryTest::retrievesDiffOfFile() {
  const QList<GitItem> items = GitQuery::searchFiles(
      m_repoDir, QStringLiteral("bin/ql_osd_renderer.py"), QStringLiteral("D"));

  QVERIFY(!items.isEmpty());
  const GitItem &deletedItem = items.first();

  QString error;
  const QString diff = GitQuery::getFileDiff(m_repoDir, deletedItem, &error);

  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(diff.contains(QStringLiteral("diff --git a/bin/ql_osd_renderer.py")));
  QVERIFY(diff.contains(QStringLiteral("deleted file mode")));
  QVERIFY(diff.contains(QStringLiteral("-def render_ql():")));
}

void GitQueryTest::retrievesCombinedDiffOfAdjacentCommits() {
  const QList<GitItem> items =
      GitQuery::searchFiles(m_repoDir, QStringLiteral("bin/ql_osd_renderer.py"));
  // Items are newest-first: [0]=Deleted, [1]=Modified, [2]=Added.
  QCOMPARE(items.size(), 3);

  // Combining Deleted + Modified shows deletion of the initial content.
  QString error;
  const QString delAndModDiff =
      GitQuery::getCombinedFileDiff(m_repoDir, {items.at(0), items.at(1)}, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(delAndModDiff.contains(QStringLiteral("deleted file mode")));
  QVERIFY(delAndModDiff.contains(QStringLiteral("-    return 'ql_osd'")));
  QVERIFY(!delAndModDiff.contains(QStringLiteral("updated")));

  // Combining Modified + Added (root commit) shows new file with updated content.
  const QString modAndAddDiff =
      GitQuery::getCombinedFileDiff(m_repoDir, {items.at(1), items.at(2)}, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(modAndAddDiff.contains(QStringLiteral("new file mode")));
  QVERIFY(modAndAddDiff.contains(QStringLiteral("+    print('updated')")));
}

void GitQueryTest::groupsItemsByCommit() {
  QString error;
  const QList<GitItem> items = GitQuery::searchFiles(m_repoDir, QStringLiteral("**/*"), QString(),
                                                     QString(), QString(), 500, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(items.size(), 6);

  const QList<GitCommitGroup> groups = GitQuery::groupByCommit(items);
  QCOMPARE(groups.size(), 3);
  QVERIFY(groups.first().isValid());
  QCOMPARE(groups.first().commitHash, items.first().commitHash);
  // Newest commit touches the deleted renderer and the added watcher.
  QCOMPARE(groups.first().fileCount(), 2);
  // The root commit adds three files.
  QCOMPARE(groups.last().fileCount(), 3);
  // Order between groups follows git log (newest first).
  QCOMPARE(groups.at(1).commitHash, items.at(2).commitHash);

  QList<GitItem> withDuplicate = items;
  withDuplicate.append(items.first());
  QCOMPARE(GitQuery::groupByCommit(withDuplicate).first().fileCount(), 2);
}

void GitQueryTest::pathFilteredCommitGroupsKeepAllFiles() {
  QTemporaryDir repo;
  QVERIFY(repo.isValid());
  QVERIFY(initRepo(repo.path()));
  QVERIFY(writeBytesAt(repo.path() + QStringLiteral("/notes/alpha.txt"), "alpha\n"));
  QVERIFY(writeBytesAt(repo.path() + QStringLiteral("/notes/beta.txt"), "beta\n"));
  QVERIFY(runGitAt(repo.path(), {QStringLiteral("add"), QStringLiteral(".")}));
  QVERIFY(runGitAt(repo.path(), {QStringLiteral("commit"), QStringLiteral("-m"),
                                 QStringLiteral("add notes")}));

  const QList<GitItem> matching = GitQuery::searchFiles(repo.path(), QStringLiteral("beta.txt"));
  QCOMPARE(matching.size(), 1);
  QCOMPARE(matching.first().filePath, QStringLiteral("notes/beta.txt"));

  QString error;
  const QList<GitItem> allFiles = GitQuery::allFilesForCommits(repo.path(), matching, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  const QList<GitCommitGroup> groups = GitQuery::groupByCommit(allFiles);
  QCOMPARE(groups.size(), 1);
  QCOMPARE(groups.first().fileCount(), 2);
  QCOMPARE(groups.first().files.at(0).filePath, QStringLiteral("notes/alpha.txt"));
  QCOMPARE(groups.first().files.at(1).filePath, QStringLiteral("notes/beta.txt"));
}

void GitQueryTest::commitDiffOmitsTheCommitMessage() {
  const QList<GitItem> items = GitQuery::searchFiles(m_repoDir, QStringLiteral("**/*"));
  const QList<GitCommitGroup> groups = GitQuery::groupByCommit(items);
  QCOMPARE(groups.size(), 3);

  QString error;
  const QString diff = GitQuery::getCommitDiff(m_repoDir, groups.first().files, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(diff.contains(
      QStringLiteral("diff --git a/bin/ql_osd_renderer.py b/bin/ql_osd_renderer.py")));
  QVERIFY(diff.contains(QStringLiteral("diff --git a/bin/app-watcher.sh b/bin/app-watcher.sh")));
  QVERIFY(!diff.startsWith(QStringLiteral("commit ")));
  QVERIFY(!diff.contains(QStringLiteral("Author:")));
  QVERIFY(!diff.contains(QStringLiteral("Date:")));
  QVERIFY(!diff.contains(QStringLiteral("Remove ql_osd_renderer and add app-watcher")));
}

void GitQueryTest::dateAndDiffFiltersWork() {
  const struct {
    const char *filter;
    bool (GitItem::*predicate)() const;
  } cases[] = {{"D", &GitItem::isDeleted}, {"A", &GitItem::isAdded}};
  for (const auto &c : cases) {
    const QList<GitItem> items = GitQuery::searchFiles(m_repoDir, QStringLiteral("**/*osd*.py"),
                                                       QString::fromLatin1(c.filter));
    QVERIFY(!items.isEmpty());
    for (const auto &item : items) {
      QVERIFY((item.*c.predicate)());
    }
  }
}

void GitQueryTest::pathMatchesWildcardsLikeGitPathspec() {
  // The working-tree filter has to agree with the pathspec git applies to the
  // history search: `*` crosses directory separators in both.
  QVERIFY(GitQuery::pathMatchesPattern(QStringLiteral("notes/a.md"), QStringLiteral("notes")));
  QVERIFY(GitQuery::pathMatchesPattern(QStringLiteral("notes/sub/b.md"), QStringLiteral("notes")));
  QVERIFY(
      GitQuery::pathMatchesPattern(QStringLiteral("src/sub/foo.rs"), QStringLiteral("src/*.rs")));
  QVERIFY(GitQuery::pathMatchesPattern(QStringLiteral("src/main.rs"), QStringLiteral("src/*.rs")));
  QVERIFY(!GitQuery::pathMatchesPattern(QStringLiteral("lib/main.rs"), QStringLiteral("src/*.rs")));
  QVERIFY(GitQuery::pathMatchesPattern(QStringLiteral("deep/a/b/osd.py"),
                                       QStringLiteral("**/*osd*.py")));
  // `?` is still one character that is not a separator.
  QVERIFY(GitQuery::pathMatchesPattern(QStringLiteral("src/a.rs"), QStringLiteral("src/?.rs")));
  QVERIFY(!GitQuery::pathMatchesPattern(QStringLiteral("src/ab.rs"), QStringLiteral("src/?.rs")));
}

void GitQueryTest::findsNonAsciiAndSpecialFileNames() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));

  const QString cafePath = QStringLiteral("docs/caf\u00E9.md");
  const QString tabPath = QStringLiteral("docs/tab\tname.md");
  QVERIFY(writeBytesAt(repo + QLatin1Char('/') + cafePath, "first\n"));
  QVERIFY(writeBytesAt(repo + QLatin1Char('/') + tabPath, "tabbed\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("add")}));
  QVERIFY(writeBytesAt(repo + QLatin1Char('/') + cafePath, "first\nsecond\n"));
  QVERIFY(
      runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-am"), QStringLiteral("edit")}));

  QString error;
  const QList<GitItem> items = GitQuery::searchFiles(repo, QStringLiteral("**/*"), QString(),
                                                     QString(), QString(), 100, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));

  GitItem cafe;
  bool foundTab = false;
  for (const GitItem &item : items) {
    if (item.filePath == cafePath && item.isModified()) {
      cafe = item;
    }
    if (item.filePath == tabPath) {
      foundTab = true;
    }
    // git's quoted form would carry the octal escapes and the quotes.
    QVERIFY(!item.filePath.startsWith(QLatin1Char('"')));
  }
  QVERIFY(!cafe.commitHash.isEmpty());
  QVERIFY(foundTab);

  // The exact path has to resolve for the content and diff lookups too.
  const QString content = GitQuery::getFileContent(repo, cafe, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(content.contains(QStringLiteral("second")));

  const QString diff = GitQuery::getFileDiff(repo, cafe, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(diff.contains(QStringLiteral("+second")));
}

void GitQueryTest::showsRenamesAsRenamesInSingleCommitDiff() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/old name.txt"), "one\ntwo\nthree\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("add")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("mv"), QStringLiteral("old name.txt"),
                          QStringLiteral("new name.txt")}));
  QVERIFY(
      runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("rename")}));

  // The pattern has to match both names, or git's own pathspec hides the old
  // path and the log reports the file as an addition.
  QString error;
  const QList<GitItem> items = GitQuery::searchFiles(
      repo, QStringLiteral("*.txt"), QStringLiteral("R"), QString(), QString(), 100, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(items.size(), 1);
  const GitItem &renamed = items.first();
  QVERIFY(renamed.isRenamed());
  QCOMPARE(renamed.oldFilePath, QStringLiteral("old name.txt"));
  QCOMPARE(renamed.filePath, QStringLiteral("new name.txt"));

  const QString diff = GitQuery::getFileDiff(repo, renamed, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(diff.contains(QStringLiteral("rename from old name.txt")));
  QVERIFY(diff.contains(QStringLiteral("rename to new name.txt")));
  QVERIFY(!diff.contains(QStringLiteral("new file mode")));
}

void GitQueryTest::workingTreeDeletedRenameFallsBackToOldPath() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(repo + QStringLiteral("/moved.txt"), "kept content\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("add")}));

  // Renamed in the index, then deleted in the working tree: the path the row
  // names is not in HEAD at all.
  QVERIFY(runGitAt(
      repo, {QStringLiteral("mv"), QStringLiteral("moved.txt"), QStringLiteral("renamed.txt")}));
  QVERIFY(QFile::remove(repo + QStringLiteral("/renamed.txt")));

  QString error;
  const QList<GitItem> changes = GitQuery::workingTreeChanges(repo, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  GitItem deleted;
  bool found = false;
  for (const GitItem &item : changes) {
    if (item.filePath == QStringLiteral("renamed.txt")) {
      deleted = item;
      found = true;
    }
  }
  QVERIFY(found);
  QVERIFY(deleted.isDeleted());
  QVERIFY(deleted.workingTree);
  QCOMPARE(deleted.oldFilePath, QStringLiteral("moved.txt"));

  const QString content = GitQuery::getFileContent(repo, deleted, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(content, QStringLiteral("kept content\n"));
}

void GitQueryTest::untrackedDirectorySymlinkDiffShowsTheLinkTarget() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));

  const QString linkPath = repo + QStringLiteral("/apps/musicplayer/plasmoids/common-ui");
  const QString targetPath = repo + QStringLiteral("/apps/libs/common-qt-qml/CommonUi");
  QVERIFY(QDir().mkpath(QFileInfo(linkPath).absolutePath()));
  QVERIFY(QDir().mkpath(targetPath));
  const QByteArray target = QByteArrayLiteral("../../libs/common-qt-qml/CommonUi");
  const QByteArray encodedLink = QFile::encodeName(linkPath);
  QVERIFY(::symlink(target.constData(), encodedLink.constData()) == 0);
  QVERIFY(QFileInfo(linkPath).isSymLink());
  QVERIFY(QFileInfo(linkPath).isDir());

  QString error;
  const QList<GitItem> changes = GitQuery::workingTreeChanges(repo, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  GitItem link;
  bool found = false;
  for (const GitItem &item : changes) {
    if (item.filePath == QStringLiteral("apps/musicplayer/plasmoids/common-ui")) {
      link = item;
      found = true;
      break;
    }
  }
  QVERIFY(found);
  QVERIFY(link.untracked);

  const QString diff = GitQuery::getWorkingTreeDiff(repo, link, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(diff.contains(QStringLiteral("new file mode 120000")));
  QVERIFY(diff.contains(QStringLiteral("--- /dev/null")));
  QVERIFY(diff.contains(QStringLiteral("+../../libs/common-qt-qml/CommonUi")));
  QVERIFY(!diff.contains(QStringLiteral("Could not access")));
  QVERIFY(!diff.contains(QStringLiteral("+++ /dev/null")));
}

void GitQueryTest::unstagedRenameShowsOneDiff() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  QVERIFY(writeBytesAt(dir.filePath("old name"), "contents\n"));
  QVERIFY(runGitAt(repo, {"add", "old name"}));
  QVERIFY(runGitAt(repo, {"commit", "-m", "seed"}));
  QVERIFY(QFile::rename(dir.filePath("old name"), dir.filePath("new name")));
  QVERIFY(runGitAt(repo, {"add", "-N", "new name"}));

  QString error;
  const auto changes = GitQuery::workingTreeChanges(repo, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(changes.size(), 1);
  QVERIFY(changes.first().isRenamed());
  QCOMPARE(changes.first().oldFilePath, QStringLiteral("old name"));
  QCOMPARE(changes.first().filePath, QStringLiteral("new name"));
  const QString diff = GitQuery::getWorkingTreeDiff(repo, changes.first(), &error);
  QVERIFY2(diff.contains("rename from old name"), qPrintable(diff + error));
  QVERIFY(diff.contains("rename to new name"));
}

void GitQueryTest::combinedDiffKeepsFilteredSelectionToItsOwnCommits() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  const QString path = repo + QStringLiteral("/log.txt");
  QVERIFY(writeBytesAt(path, "line1\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("one")}));
  for (const char *line : {"line2", "line3", "line4"}) {
    QVERIFY(writeBytesAt(path, readBytesAt(path) + line + "\n"));
    QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-am"), line}));
  }

  QString error;
  const QList<GitItem> items = GitQuery::searchFiles(repo, QStringLiteral("log.txt"), QString(),
                                                     QString(), QString(), 100, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(items.size(), 4); // newest first: line4, line3, line2, line1

  // Rows 0 and 2 look adjacent in a filtered list but skip the line3 commit.
  // Their "range" diff would show changes the user never selected.
  QString diff = GitQuery::getCombinedFileDiff(repo, {items.at(0), items.at(2)}, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(countOccurrences(diff, QStringLiteral("diff --git")), 2);
  QVERIFY(diff.contains(QStringLiteral("+line4")));
  QVERIFY(diff.contains(QStringLiteral("+line2")));
  QVERIFY(!diff.contains(QStringLiteral("+line3")));

  // A complete adjacent selection still shows one diff across the range.
  diff = GitQuery::getCombinedFileDiff(repo, {items.at(0), items.at(1)}, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(countOccurrences(diff, QStringLiteral("diff --git")), 1);
  QVERIFY(diff.contains(QStringLiteral("+line3")));
  QVERIFY(diff.contains(QStringLiteral("+line4")));
}

void GitQueryTest::combinedDiffOfSeparateBranchesShowsEachCommit() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString repo = dir.path();
  QVERIFY(initRepo(repo));
  const QString path = repo + QStringLiteral("/shared.txt");
  QVERIFY(writeBytesAt(path, "base\n"));
  QVERIFY(runGitAt(repo, {QStringLiteral("add"), QStringLiteral("-A")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("base")}));

  QVERIFY(runGitAt(repo,
                   {QStringLiteral("checkout"), QStringLiteral("-b"), QStringLiteral("feature")}));
  QVERIFY(writeBytesAt(path, "base\nfeature\n"));
  QVERIFY(runGitAt(
      repo, {QStringLiteral("commit"), QStringLiteral("-am"), QStringLiteral("feature change")}));
  QVERIFY(runGitAt(repo, {QStringLiteral("checkout"), QStringLiteral("main")}));
  QVERIFY(writeBytesAt(path, "base\nmain\n"));
  QVERIFY(runGitAt(
      repo, {QStringLiteral("commit"), QStringLiteral("-am"), QStringLiteral("main change")}));

  QString error;
  const QList<GitItem> items = GitQuery::searchFiles(repo, QStringLiteral("shared.txt"), QString(),
                                                     QString(), QString(), 100, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(items.size() >= 3);

  GitItem mainChange;
  GitItem featureChange;
  for (const GitItem &item : items) {
    if (item.commitSubject == QStringLiteral("main change")) {
      mainChange = item;
    } else if (item.commitSubject == QStringLiteral("feature change")) {
      featureChange = item;
    }
  }
  QVERIFY(!mainChange.commitHash.isEmpty());
  QVERIFY(!featureChange.commitHash.isEmpty());

  // Neither commit is an ancestor of the other: diffing "across" them would
  // show a change they never made, so each commit's own diff is shown.
  const QString diff = GitQuery::getCombinedFileDiff(repo, {mainChange, featureChange}, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(countOccurrences(diff, QStringLiteral("diff --git")), 2);
  QVERIFY(diff.contains(QStringLiteral("+main")));
  QVERIFY(diff.contains(QStringLiteral("+feature")));
}


QTEST_GUILESS_MAIN(GitQueryTest)

#include "gitquery_test.moc"
