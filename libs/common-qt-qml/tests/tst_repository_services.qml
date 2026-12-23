import QtQuick
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiRepositoryServices"

    Component {
        id: bookmarksComponent
        ChromiumBookmarks {}
    }

    Component {
        id: gitRepositoryComponent
        GitRepository {}
    }

    function test_chromiumBookmarksLoadsNestedRows() {
        const reader = createTemporaryObject(bookmarksComponent, testCase)
        verify(reader !== null)

        const entries = reader.load(Qt.resolvedUrl("fixtures/chromium-bookmarks.json"))
        compare(entries.length, 1)
        compare(entries[0].title, "Qt Documentation")
        compare(entries[0].url, "https://doc.qt.io/")
        compare(entries[0].folderPath, "Reading / Qt")
        compare(entries[0].titleLower, "qt documentation")
        compare(entries[0].urlLower, "https://doc.qt.io/")
        compare(entries[0].folderLower, "reading / qt")
        compare(entries[0].dateAdded, 5355526400000)
    }

    function test_gitRepositoryWrapperExposesWorkerSafeOperations() {
        const repository = createTemporaryObject(gitRepositoryComponent, testCase)
        verify(repository !== null)
        compare(repository.workingDirectory, "")
        compare(repository.pendingRequests, 0)
        verify(typeof repository.run === "function")
        verify(typeof repository.runAsync === "function")
        verify(typeof repository.pullRebaseAsync === "function")
        verify(typeof repository.pushAsync === "function")
        verify(typeof repository.addAsync === "function")
        verify(typeof repository.commitAsync === "function")

        repository.workingDirectory = "/path/that/does/not/exist"
        compare(repository.workingDirectory, "/path/that/does/not/exist")
        verify(!repository.isRepository())
    }
}
