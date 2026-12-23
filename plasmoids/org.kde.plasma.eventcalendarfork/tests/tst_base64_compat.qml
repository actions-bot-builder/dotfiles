import QtQuick
import QtTest

import "../contents/ui/lib/Base64Compat.js" as Base64Compat


TestCase {
	name: "Base64Compat"

	function test_roundtrip_unicode_and_ascii() {
		var input = "plain ascii and Bhilai \u2600 \ud83d\udcc5"
		var encoded = Base64Compat.base64EncodeString(input)
		var decoded = Base64Compat.base64DecodeToString(encoded)
		compare(decoded, input)
	}
}
