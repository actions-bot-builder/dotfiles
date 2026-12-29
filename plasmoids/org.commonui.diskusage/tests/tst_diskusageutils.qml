import QtQuick
import QtTest

import "../contents/ui/DiskUsageUtils.js" as DiskUsageUtils

TestCase {
    name: "DiskUsageUtils"

    function test_usageToneChangesOnlyAtTheLimitThresholds() {
        compare(DiskUsageUtils.usageTone(0), "text")
        compare(DiskUsageUtils.usageTone(79), "text")
        compare(DiskUsageUtils.usageTone(80), "warning")
        compare(DiskUsageUtils.usageTone(89), "warning")
        compare(DiskUsageUtils.usageTone(90), "danger")
        compare(DiskUsageUtils.usageTone(100), "danger")
        compare(DiskUsageUtils.usageTone(undefined), "text")
        compare(DiskUsageUtils.usageTone(NaN), "text")
        compare(DiskUsageUtils.usageTone(Infinity), "text")
        compare(DiskUsageUtils.usageTone(-1), "text")
    }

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
        // A string starting with a slash must not be mistaken for a list of paths.
        compare(DiskUsageUtils.firstMountPath({ mounts: "/mnt" }), "")
    }

    function test_parseIdListAndSetIdInList() {
        compare(DiskUsageUtils.parseIdList("not-json"), [])
        compare(DiskUsageUtils.parseIdList('["partuuid:a", "", "partuuid:a", 7, " serial:b "]'),
                ["partuuid:a", "serial:b"])
        // Serialized scalars and strings must not be iterated character by character.
        compare(DiskUsageUtils.parseIdList('"partuuid:a"'), [])
        compare(DiskUsageUtils.parseIdList("42"), [])
        compare(DiskUsageUtils.parseIdList("null"), [])
        compare(DiskUsageUtils.parseIdList("true"), [])
        compare(DiskUsageUtils.parseIdList("{}"), [])
        compare(DiskUsageUtils.parseIdList({ length: 2, 0: "partuuid:a", 1: "partuuid:a" }),
                ["partuuid:a"])

        const added = DiskUsageUtils.setIdInList(["partuuid:a"], "serial:b", true)
        compare(added, ["partuuid:a", "serial:b"])
        compare(DiskUsageUtils.setIdInList(added, "serial:b", true), ["partuuid:a", "serial:b"])
        compare(DiskUsageUtils.setIdInList(added, "partuuid:a", false), ["serial:b"])
        compare(DiskUsageUtils.setIdInList(added, "  ", true), ["partuuid:a", "serial:b"])
        compare(DiskUsageUtils.setIdInList(added, 42, true), ["partuuid:a", "serial:b"])
    }

    function test_parseKnownDisksRejectsScalarsAndNormalizesTotals() {
        compare(DiskUsageUtils.parseKnownDisks("not-json"), [])
        compare(DiskUsageUtils.parseKnownDisks('"partuuid:a"'), [])
        compare(DiskUsageUtils.parseKnownDisks("42"), [])
        compare(DiskUsageUtils.parseKnownDisks("null"), [])
        compare(DiskUsageUtils.parseKnownDisks('[{"id":"partuuid:a","total":-5},{"id":""}]').length, 1)
        const parsed = DiskUsageUtils.parseKnownDisks('[{"id":"partuuid:a","total":-5}]')
        compare(parsed[0].id, "partuuid:a")
        compare(parsed[0].total, 0)

        // A malformed update must fall back to the previous known metadata.
        const merged = DiskUsageUtils.mergeDiscoveredDisks([
            { id: "partuuid:a", name: "/", device: "/dev/sda1", total: 1000 }
        ], [
            { id: "partuuid:a", name: "/", device: "/dev/sda2", total: "bad" }
        ])
        compare(merged.length, 1)
        compare(merged[0].total, 1000)
        compare(merged[0].device, "/dev/sda2")
    }

    function test_mergeDiscoveredDisksRetainsDisconnectedAndUpdatesLiveMetadata() {
        const discovered = DiskUsageUtils.mergeDiscoveredDisks([], [
            { id: "partuuid:internal", name: "/", device: "/dev/sda1", fstype: "btrfs", model: "NVMe", total: 1000, auto_external: false },
            { id: "partuuid:usb", name: "Backup (External)", device: "/dev/sdb1", fstype: "ext4", model: "Dock", total: 2000, auto_external: false },
            { id: "", name: "Ignored" }
        ])
        compare(discovered.length, 2)
        compare(discovered[1].id, "partuuid:usb")

        // Disconnecting the external drive retains its discovered record, and
        // reconnecting on another device node updates its device metadata.
        const whileDisconnected = DiskUsageUtils.mergeDiscoveredDisks(discovered, [
            { id: "partuuid:internal", name: "/", device: "/dev/sda1", fstype: "btrfs", model: "NVMe", total: 1000, auto_external: false }
        ])
        compare(whileDisconnected.length, 2)
        compare(whileDisconnected[1].device, "/dev/sdb1")

        const reconnected = DiskUsageUtils.mergeDiscoveredDisks(whileDisconnected, [
            { id: "partuuid:internal", name: "/", device: "/dev/sda1", fstype: "btrfs", model: "NVMe", total: 1000, auto_external: false },
            { id: "partuuid:usb", name: "Backup (External)", device: "/dev/sdc1", fstype: "ext4", model: "Dock", total: 2000, auto_external: true }
        ])
        compare(reconnected.length, 2)
        compare(reconnected[1].device, "/dev/sdc1")
        compare(reconnected[1].autoExternal, true)
    }

    function test_buildConfigDisksExposesDisconnectedAndExternalStates() {
        const known = [
            { id: "partuuid:internal", name: "/", device: "/dev/sda1", fstype: "btrfs", model: "SSD", total: 500, autoExternal: false },
            { id: "partuuid:dock", name: "/mnt/dock", device: "/dev/sdb1", fstype: "ext4", model: "SATA Dock", total: 2000, autoExternal: false },
            { id: "partuuid:usb", name: "Thumb (External)", device: "/dev/sdc1", fstype: "vfat", model: "USB", total: 64, autoExternal: true }
        ]
        const live = [
            { id: "partuuid:internal", name: "/", device: "/dev/sda1", fstype: "btrfs", model: "SSD", total: 500, mounted: true, external: false, auto_external: false },
            { id: "partuuid:usb", name: "Thumb (External)", device: "/dev/sdc1", fstype: "vfat", model: "USB", total: 64, mounted: false, external: true, auto_external: true }
        ]
        const entries = DiskUsageUtils.buildConfigDisks(known, live, ["partuuid:dock"])
        compare(entries.length, 3)
        compare(entries[0].connected, true)
        compare(entries[0].mounted, true)
        compare(entries[0].external, false)
        compare(entries[1].connected, false)
        compare(entries[1].userExternal, true)
        compare(entries[1].autoExternal, false)
        compare(entries[1].external, true)
        compare(entries[2].connected, true)
        compare(entries[2].mounted, false)
        compare(entries[2].autoExternal, true)
        compare(entries[2].userExternal, false)
        compare(entries[2].external, true)
    }
}
