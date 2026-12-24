// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick

import CommonUi 1.0 as UI
import "./lib"

QtObject {
	id: notificationManager

	property var executable: ExecUtil {}

	function notifyWithNotifySend(args, callback) {
		var cmd = ['notify-send']
		if (args.appName) {
			cmd.push('-a', args.appName)
		}
		if (args.appIcon) {
			cmd.push('-i', args.appIcon)
		}
		if (typeof args.expireTimeout !== 'undefined') {
			cmd.push('-t', args.expireTimeout)
		}
		var sanitizedSummary = executable.sanitizeString(args.summary)
		var sanitizedBody = executable.sanitizeString(args.body)
		cmd.push(sanitizedSummary)
		cmd.push(sanitizedBody)
		executable.execArgv(cmd, function(cmd, exitCode, exitStatus, stdout, stderr) {
			if (exitCode !== 0) {
				logger.log('notify-send failed', exitCode, stderr)
			}
			if (typeof callback === 'function') {
				callback('')
			}
		})
	}

	function notify(args, callback) {
		logger.debugJSON('NotificationMananger.notify', args)
		args.sound = args.sound || args.soundFile

		var cmd = [
			'python3',
			UI.PathUtils.localFilePath(Qt.resolvedUrl("../scripts/notification.py")),
		]
		if (args.appName) {
			cmd.push('--app-name', args.appName)
		}
		if (args.appIcon) {
			cmd.push('--icon', args.appIcon)
		}
		if (args.sound) {
			cmd.push('--sound', args.sound)
			if (args.loop) {
				cmd.push('--loop', args.loop)
			}
		}
		if (typeof args.expireTimeout !== 'undefined') {
			cmd.push('--timeout', args.expireTimeout)
		}
		if (args.actions) {
			for (var i = 0; i < args.actions.length; i++) {
				var action = args.actions[i]
				cmd.push('--action', action)
			}
		}
		cmd.push('--metadata', '' + Date.now())
		var sanitizedSummary = executable.sanitizeString(args.summary)
		var sanitizedBody = executable.sanitizeString(args.body)
		cmd.push(sanitizedSummary)
		cmd.push(sanitizedBody)
		executable.execArgv(cmd, function(cmd, exitCode, exitStatus, stdout, stderr) {
			if (exitCode !== 0) {
				logger.log('notification.py failed, falling back to notify-send', exitCode, stderr)
				notifyWithNotifySend(args, callback)
				return
			}
			var actionId = stdout.replace('\n', ' ').trim()
			if (typeof callback === 'function') {
				callback(actionId)
			}
		})
	}
}
