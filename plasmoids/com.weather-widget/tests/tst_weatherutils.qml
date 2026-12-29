import QtQuick
import QtTest
import "../contents/code/data-loader.js" as DataLoader
import "../contents/code/unit-utils.js" as UnitUtils
import "../contents/code/model-utils.js" as ModelUtils

TestCase {
    name: "WeatherUtils"

    function test_cacheKeyNormalizesMissingIdentifiers() {
        compare(DataLoader.generateCacheKey(null), DataLoader.generateCacheKey(""))
        compare(DataLoader.generateCacheKey(undefined), DataLoader.generateCacheKey(""))
        verify(DataLoader.generateCacheKey("Berlin").indexOf("cache_") === 0)
        verify(DataLoader.generateCacheKey("Berlin") !== DataLoader.generateCacheKey("Paris"))
    }

    function test_xmlValidationRejectsNonStringsAndJunk() {
        compare(DataLoader.isXmlStringValid(null), false)
        compare(DataLoader.isXmlStringValid(undefined), false)
        compare(DataLoader.isXmlStringValid(42), false)
        compare(DataLoader.isXmlStringValid({}), false)
        compare(DataLoader.isXmlStringValid(""), false)
        compare(DataLoader.isXmlStringValid("<html></html>"), false)
        compare(DataLoader.isXmlStringValid("<?xml version=\"1.0\"?><weatherdata/>"), true)
        compare(DataLoader.isXmlStringValid("<weatherdata></weatherdata>"), true)
        compare(DataLoader.isXmlStringValid("<current></current>"), true)
        // Byte-order marks and surrounding whitespace are normal for exported files.
        compare(DataLoader.isXmlStringValid("\uFEFF \n\t<?xml version=\"1.0\"?>"), true)
        compare(DataLoader.isXmlStringValid("  \n<weatherdata/>"), true)
    }

    function test_jsonValidationRejectsNonStringsAndInvalidPayloads() {
        compare(DataLoader.isJsonString(null), false)
        compare(DataLoader.isJsonString(undefined), false)
        compare(DataLoader.isJsonString(123), false)
        compare(DataLoader.isJsonString({ a: 1 }), false)
        compare(DataLoader.isJsonString(""), false)
        compare(DataLoader.isJsonString("{"), false)
        compare(DataLoader.isJsonString("null"), true)
        compare(DataLoader.isJsonString("[]"), true)
        compare(DataLoader.isJsonString('{"ok":true}'), true)
    }

    function test_temperatureConversionsAndRounding() {
        compare(UnitUtils.getTemperatureNumber("20", UnitUtils.TemperatureType.CELSIUS), 20)
        compare(UnitUtils.getTemperatureNumber("20.4", UnitUtils.TemperatureType.CELSIUS), 20)
        compare(UnitUtils.getTemperatureNumber("20", UnitUtils.TemperatureType.FAHRENHEIT), 68)
        compare(UnitUtils.getTemperatureNumber("-40", UnitUtils.TemperatureType.FAHRENHEIT), -40)
        compare(UnitUtils.getTemperatureNumber("0", UnitUtils.TemperatureType.KELVIN), 273)
        compare(UnitUtils.kelvinToCelsia(273.15), 0)
        compare(UnitUtils.getTemperatureNumberExt("20", UnitUtils.TemperatureType.CELSIUS), "20\u00b0")
        compare(UnitUtils.getTemperatureNumberExt("0", UnitUtils.TemperatureType.FAHRENHEIT), "32\u00b0")
        // Kelvin has no degree symbol in the display format.
        compare(UnitUtils.getTemperatureNumberExt("0", UnitUtils.TemperatureType.KELVIN), "273")
    }

    function test_pressureAndWindConversions() {
        compare(UnitUtils.getPressureNumber(1013.25, UnitUtils.PressureType.HPA), 1013.25)
        compare(UnitUtils.getPressureNumber(1013.25, UnitUtils.PressureType.INHG), 29.9)
        compare(UnitUtils.getPressureNumber(1013.25, UnitUtils.PressureType.MMHG), 760)

        compare(UnitUtils.getWindSpeedNumber(10, UnitUtils.WindSpeedType.MPS), 10)
        compare(UnitUtils.getWindSpeedNumber(10, UnitUtils.WindSpeedType.MPH), 22.4)
        compare(UnitUtils.getWindSpeedNumber(10, UnitUtils.WindSpeedType.KMH), 36)
    }

    function test_hourAndMeridiemFormatting() {
        compare(UnitUtils.getHourText(0, true), "12")
        compare(UnitUtils.getHourText(1, true), "01")
        compare(UnitUtils.getHourText(12, true), "12")
        compare(UnitUtils.getHourText(13, true), "01")
        compare(UnitUtils.getHourText(0, false), "00")
        compare(UnitUtils.getHourText(9, false), "09")
        compare(UnitUtils.getHourText(13, false), "13")
        compare(UnitUtils.getAmOrPm(0), "AM")
        compare(UnitUtils.getAmOrPm(11), "AM")
        compare(UnitUtils.getAmOrPm(12), "PM")
        compare(UnitUtils.getAmOrPm(23), "PM")
    }

    function test_timezoneConversions() {
        const utc = new Date(Date.UTC(2026, 0, 1, 0, 0, 0))
        compare(UnitUtils.convertDate(utc, UnitUtils.TimezoneType.USER_LOCAL_TIME, 0).getTime(),
                utc.getTime())
        compare(UnitUtils.localTime("2026-01-01T00:00:00Z", 3600).toISOString(),
                "2026-01-01T01:00:00.000Z")
        compare(UnitUtils.localTime("2026-01-01T00:00:00Z", -5400).toISOString(),
                "2025-12-31T22:30:00.000Z")
    }

    function test_populateNextDaysObjectHandlesMissingEntries() {
        const nextDays = ModelUtils.createEmptyNextDaysObject()
        compare(nextDays.tempInfoArray.length, 0)
        compare(nextDays.dayTitle, "")

        // Sparse/undefined slots must behave like null rather than leaking
        // undefined into the model's row bindings.
        nextDays.tempInfoArray = [
            { temperature: "1", iconName: "a", isPast: false },
            null,
            { temperature: "3", iconName: "c", isPast: true }
        ]
        ModelUtils.populateNextDaysObject(nextDays)

        compare(nextDays.temperature0, "1")
        compare(nextDays.iconName0, "a")
        compare(nextDays.isPast0, false)
        compare(nextDays.hidden0, false)
        compare(nextDays.temperature1, 0)
        compare(nextDays.iconName1, "")
        compare(nextDays.isPast1, false)
        compare(nextDays.hidden1, true)
        compare(nextDays.temperature2, "3")
        compare(nextDays.iconName2, "c")
        compare(nextDays.isPast2, true)
        compare(nextDays.hidden2, false)
        compare(nextDays.temperature3, 0)
        compare(nextDays.hidden3, true)
    }
}
