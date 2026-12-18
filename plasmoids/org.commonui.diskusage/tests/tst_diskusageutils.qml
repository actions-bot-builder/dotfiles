import QtQuick
import QtTest

import "../contents/ui/DiskUsageUtils.js" as DiskUsageUtils

TestCase {
    name: "DiskUsageUtils"

    function test_firstMountPathSkipsEmptyAndRelativeEntries() {
        compare(DiskUsageUtils.firstMountPath({
            mounts: ["", "relative/path", "/mnt/My Disk", "/mnt/second"]
        }), "/mnt/My Disk")
        compare(DiskUsageUtils.firstMountPath({ mounts: [] }), "")
        compare(DiskUsageUtils.firstMountPath({}), "")
        compare(DiskUsageUtils.firstMountPath(null), "")
    }

    function test_firstMountPathAcceptsListLikeSequences() {
        // Inside a ListView delegate the same list arrives as a list-like
        // sequence rather than a JavaScript Array.
        compare(DiskUsageUtils.firstMountPath({
            mounts: { length: 2, 0: "relative/path", 1: "/mnt/My Disk" }
        }), "/mnt/My Disk")
        compare(DiskUsageUtils.firstMountPath({ mounts: { length: 0 } }), "")
        compare(DiskUsageUtils.firstMountPath({ mounts: { length: 1, 0: 42 } }), "")
        compare(DiskUsageUtils.firstMountPath({ mounts: "not-a-list" }), "")
    }
}
