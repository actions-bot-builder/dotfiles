var WeatherFont = {

    // Exact glyph bounds in em units from contents/fonts/weathericons-regular-webfont-2.0.11.ttf.
    // yMin is the bottom ink edge relative to baseline (+ above, - below); xMax is the right ink edge.
    metricsByCode: {
        '\uf00d': { yMin: -0.1772, xMax: 1.107 }, // wi-day-sunny
        '\uf02e': { yMin:  0.0142, xMax: 0.737 }, // wi-night-clear
        '\uf00c': { yMin: -0.0698, xMax: 1.241 }, // wi-day-sunny-overcast
        '\uf081': { yMin:  0.0000, xMax: 0.859 }, // wi-night-partly-cloudy
        '\uf002': { yMin: -0.0005, xMax: 1.400 }, // wi-day-cloudy
        '\uf086': { yMin:  0.0000, xMax: 1.131 }, // wi-night-cloudy
        '\uf013': { yMin: -0.0005, xMax: 1.157 }, // wi-cloudy
        '\uf009': { yMin: -0.3008, xMax: 1.401 }, // wi-day-showers
        '\uf029': { yMin: -0.3032, xMax: 1.138 }, // wi-night-showers
        '\uf00e': { yMin: -0.3081, xMax: 1.408 }, // wi-day-storm-showers
        '\uf02c': { yMin: -0.3062, xMax: 1.137 }, // wi-night-storm-showers
        '\uf006': { yMin: -0.3179, xMax: 1.402 }, // wi-day-rain-mix
        '\uf026': { yMin: -0.3179, xMax: 1.139 }, // wi-night-rain-mix
        '\uf00a': { yMin: -0.2881, xMax: 1.398 }, // wi-day-snow
        '\uf02a': { yMin: -0.2920, xMax: 1.138 }, // wi-night-snow
        '\uf01a': { yMin: -0.3037, xMax: 1.083 }, // wi-showers
        '\uf019': { yMin: -0.2939, xMax: 1.080 }, // wi-rain
        '\uf018': { yMin: -0.3247, xMax: 1.081 }, // wi-rain-windy
        '\uf01e': { yMin: -0.3135, xMax: 1.081 }, // wi-thunderstorm
        '\uf017': { yMin: -0.3179, xMax: 1.079 }, // wi-rain-mix
        '\uf01b': { yMin: -0.2905, xMax: 1.080 }, // wi-snow
        '\uf06b': { yMin: -0.3081, xMax: 1.408 }, // wi-day-snow-thunderstorm
        '\uf06d': { yMin: -0.3062, xMax: 1.137 }, // wi-night-snow-thunderstorm
        '\uf064': { yMin: -0.2905, xMax: 1.080 }, // wi-snow-heavy
        '\uf063': { yMin:  0.0747, xMax: 0.799 }, // wi-dust
        '\uf068': { yMin: -0.3179, xMax: 1.408 }, // wi-day-sleet-storm
        '\uf06a': { yMin: -0.3179, xMax: 1.137 }, // wi-night-sleet-storm
        '\uf01d': { yMin: -0.2998, xMax: 1.081 }, // wi-storm-showers
        '\uf00b': { yMin: -0.1147, xMax: 1.398 }, // wi-day-sprinkle
        '\uf02b': { yMin: -0.1167, xMax: 1.134 }, // wi-night-sprinkle
        '\uf010': { yMin: -0.2939, xMax: 1.404 }, // wi-day-thunderstorm
        '\uf02d': { yMin: -0.2939, xMax: 1.138 }, // wi-night-thunderstorm
        '\uf01c': { yMin: -0.1172, xMax: 1.079 }, // wi-sprinkle
        '\uf008': { yMin: -0.3037, xMax: 1.405 }, // wi-day-rain
        '\uf028': { yMin: -0.3003, xMax: 1.138 }, // wi-night-rain
        '\uf016': { yMin: -0.1382, xMax: 0.736 }, // wi-lightning
        '\uf0b5': { yMin: -0.3213, xMax: 1.085 }, // wi-sleet
        '\uf021': { yMin:  0.1416, xMax: 1.079 }, // wi-fog
        '\uf062': { yMin: -0.0767, xMax: 0.887 }, // wi-smoke
        '\uf0c8': { yMin: -0.0659, xMax: 0.809 }, // wi-volcano
        '\uf082': { yMin: -0.0054, xMax: 1.240 }, // wi-strong-wind
        '\uf056': { yMin:  0.0039, xMax: 0.725 }, // wi-tornado
        '\uf050': { yMin:  0.0088, xMax: 1.240 }, // wi-windy
        '\uf073': { yMin: -0.0234, xMax: 0.409 }, // wi-hurricane
        '\uf076': { yMin: -0.0049, xMax: 0.786 }, // wi-snowflake-cold
        '\uf072': { yMin: -0.1221, xMax: 1.132 }, // wi-hot
        '\uf015': { yMin: -0.3037, xMax: 1.079 }, // wi-hail
        '\uf052': { yMin: -0.1553, xMax: 1.262 }, // wi-sunset
        '\uf07b': { yMin:  0.1807, xMax: 0.849 }  // wi-na
    },

    // https://erikflowers.github.io/weather-icons/
    codeByName: {
        'wi-day-sunny': '\uf00d',
        'wi-night-clear': '\uf02e',
        'wi-day-sunny-overcast': '\uf00c',
        'wi-night-partly-cloudy': '\uf081',
        'wi-day-cloudy': '\uf002',
        'wi-night-cloudy': '\uf086',
        'wi-cloudy': '\uf013',
        'wi-day-showers': '\uf009',
        'wi-night-showers': '\uf029',
        'wi-day-storm-showers': '\uf00e',
        'wi-night-storm-showers': '\uf02c',
        'wi-day-rain-mix': '\uf006',
        'wi-night-rain-mix': '\uf026',
        'wi-day-snow': '\uf00a',
        'wi-night-snow': '\uf02a',
        'wi-showers': '\uf01a',
        'wi-rain': '\uf019',
        'wi-rain-windy': '\uf018',
        'wi-thunderstorm': '\uf01e',
        'wi-rain-mix': '\uf017',
        'wi-snow': '\uf01b',
        'wi-day-snow-thunderstorm': '\uf06b',
        'wi-night-snow-thunderstorm': '\uf06d',
        'wi-snow-heavy': '\uf064',
        'wi-dust': '\uf063',
        'wi-day-sleet-storm': '\uf068',
        'wi-night-sleet-storm': '\uf06a',
        'wi-storm-showers': '\uf01d',
        'wi-day-sprinkle': '\uf00b',
        'wi-night-sprinkle': '\uf02b',
        'wi-day-thunderstorm': '\uf010',
        'wi-night-thunderstorm': '\uf02d',
        'wi-sprinkle': '\uf01c',
        'wi-day-rain': '\uf008',
        'wi-night-rain': '\uf028',
        'wi-lightning': '\uf016',
        'wi-sleet': '\uf0b5',
        'wi-fog': '\uf021',
        'wi-smoke': '\uf062',
        'wi-volcano': '\uf0c8',
        'wi-strong-wind': '\uf082',
        'wi-tornado': '\uf056',
        'wi-windy': '\uf050',
        'wi-hurricane': '\uf073',
        'wi-snowflake-cold': '\uf076',
        'wi-hot': '\uf072',
        'wi-hail': '\uf015',
        'wi-sunset': '\uf052',
        'wi-na': '\uf07b'
    },

    // https://open-meteo.com/en/docs <- bottom of page, +1 for json string problem
    iconNameByOmCode: {
        '1':  ['wi-day-sunny', 'wi-night-clear'],
        '2':  ['wi-day-sunny-overcast', 'wi-night-partly-cloudy'],
        '3':  ['wi-day-cloudy', 'wi-night-cloudy'],
        '4':  ['wi-cloudy', 'wi-cloudy'],
        '46': ['wi-fog', 'wi-fog'],
        '49': ['wi-dust', 'wi-dust'],
        '52': ['wi-day-sprinkle', 'wi-night-sprinkle'],
        '54': ['wi-sprinkle', 'wi-sprinkle'],
        '56': ['wi-sprinkle', 'wi-sprinkle'],
        '57': ['wi-day-rain-mix', 'wi-night-rain-mix'],
        '58': ['wi-rain-mix', 'wi-rain-mix'],
        '62': ['wi-day-rain', 'wi-night-rain'],
        '64': ['wi-rain', 'wi-rain'],
        '66': ['wi-rain', 'wi-rain'],
        '67': ['wi-day-rain-mix', 'wi-night-rain-mix'],
        '68': ['wi-rain-mix', 'wi-rain-mix'],
        '72': ['wi-day-snow', 'wi-night-snow'],
        '74': ['wi-snow', 'wi-snow'],
        '76': ['wi-snow-heavy', 'wi-snow-heavy'],
        '78': ['wi-snowflake-cold', 'wi-snowflake-cold'],
        '81': ['wi-day-showers', 'wi-night-showers'],
        '82': ['wi-showers', 'wi-showers'],
        '83': ['wi-showers', 'wi-showers'],
        '86': ['wi-day-snow', 'wi-night-snow'],
        '87': ['wi-snow-heavy', 'wi-snow-heavy'],
        '96': ['wi-thunderstorm', 'wi-thunderstorm'],
        '97': ['wi-day-snow-thunderstorm', 'wi-night-snow-thunderstorm'],
        '100': ['wi-storm-showers', 'wi-storm-showers'],
        '1000': ['wi-na', 'wi-na'],
    },

    iconNameByYrNoCode: {
        '1':  ['wi-day-sunny', 'wi-night-clear'],
        '2':  ['wi-day-sunny-overcast', 'wi-night-partly-cloudy'],
        '3':  ['wi-day-cloudy', 'wi-night-cloudy'],
        '4':  ['wi-cloudy', 'wi-cloudy'],
        '5':  ['wi-day-showers', 'wi-night-showers'],
        '6':  ['wi-day-storm-showers', 'wi-night-storm-showers'],
        '7':  ['wi-day-rain-mix', 'wi-night-rain-mix'],
        '8':  ['wi-day-snow', 'wi-night-snow'],
        '9':  ['wi-showers', 'wi-showers'],
        '10': ['wi-rain', 'wi-rain'],
        '11': ['wi-thunderstorm', 'wi-thunderstorm'],
        '12': ['wi-rain-mix', 'wi-rain-mix'],
        '13': ['wi-snow', 'wi-snow'],
        '14': ['wi-day-snow-thunderstorm', 'wi-night-snow-thunderstorm'], //TODO no icon in fonts! using SnowSunThunder
        '15': ['wi-dust', 'wi-dust'],
        '20': ['wi-day-sleet-storm', 'wi-night-sleet-storm'],
        '21': ['wi-day-snow-thunderstorm', 'wi-night-snow-thunderstorm'],
        '22': ['wi-storm-showers', 'wi-storm-showers'],
        '23': ['wi-storm-showers', 'wi-storm-showers'], //TODO used LightRainThunder
        '24': ['wi-day-sprinkle', 'wi-night-sprinkle'], //TODO used DrizzleSun
        '25': ['wi-day-thunderstorm', 'wi-night-thunderstorm'],
        '26': ['wi-day-sleet-storm', 'wi-night-sleet-storm'], //TODO used SleetSunThunder
        '27': ['wi-day-sleet-storm', 'wi-night-sleet-storm'], //TODO used SleetSunThunder
        '28': ['wi-day-snow-thunderstorm', 'wi-night-snow-thunderstorm'], //TODO no icon in fonts! using SnowSunThunder
        '29': ['wi-day-snow-thunderstorm', 'wi-night-snow-thunderstorm'], //TODO no icon in fonts! using SnowSunThunder
        '30': ['wi-sprinkle', 'wi-sprinkle'], //TODO used Drizzle
        '31': ['wi-storm-showers', 'wi-storm-showers'], //TODO used LightRainThunder
        '32': ['wi-storm-showers', 'wi-storm-showers'], //TODO used LightRainThunder
        '33': ['wi-day-snow-thunderstorm', 'wi-night-snow-thunderstorm'], //TODO no icon in fonts! using SnowSunThunder
        '34': ['wi-day-snow-thunderstorm', 'wi-night-snow-thunderstorm'], //TODO no icon in fonts! using SnowSunThunder
        '40': ['wi-day-sprinkle', 'wi-night-sprinkle'],
        '41': ['wi-day-rain', 'wi-night-rain'],
        '42': ['wi-day-rain-mix', 'wi-night-rain-mix'], //TODO used SleetSun
        '43': ['wi-day-rain-mix', 'wi-night-rain-mix'], //TODO used SleetSun
        '44': ['wi-day-snow', 'wi-night-snow'], //TODO used SnowSun
        '45': ['wi-day-snow', 'wi-night-snow'], //TODO used SnowSun
        '46': ['wi-sprinkle', 'wi-sprinkle'],
        '47': ['wi-rain-mix', 'wi-rain-mix'], //TODO same as Sleet for now
        '48': ['wi-rain-mix', 'wi-rain-mix'], //TODO same as Sleet for now
        '49': ['wi-snow', 'wi-snow'], //TODO used Snow
        '50': ['wi-snow', 'wi-snow']  //TODO used Snow
    },

    // http://bugs.openweathermap.org/projects/api/wiki/Weather_Condition_Codes
    iconNameByOwmCode: {
        '200': ['wi-storm-showers', 'wi-storm-showers'],
        '201': ['wi-thunderstorm', 'wi-thunderstorm'],
        '202': ['wi-storm-showers', 'wi-storm-showers'],
        '210': ['wi-lightning', 'wi-lightning'],
        '211': ['wi-lightning', 'wi-lightning'],
        '212': ['wi-lightning', 'wi-lightning'],
        '221': ['wi-lightning', 'wi-lightning'],
        '230': ['wi-storm-showers', 'wi-storm-showers'],
        '231': ['wi-storm-showers', 'wi-storm-showers'],
        '232': ['wi-storm-showers', 'wi-storm-showers'],

        '300': ['wi-sprinkle', 'wi-sprinkle'],
        '301': ['wi-sprinkle', 'wi-sprinkle'],
        '302': ['wi-sprinkle', 'wi-sprinkle'],
        '310': ['wi-sprinkle', 'wi-sprinkle'],
        '311': ['wi-sprinkle', 'wi-sprinkle'],
        '312': ['wi-sprinkle', 'wi-sprinkle'],
        '313': ['wi-sprinkle', 'wi-sprinkle'],
        '314': ['wi-sprinkle', 'wi-sprinkle'],
        '321': ['wi-sprinkle', 'wi-sprinkle'],

        '500': ['wi-showers', 'wi-showers'],
        '501': ['wi-rain', 'wi-rain'],
        '502': ['wi-rain', 'wi-rain'],
        '503': ['wi-rain', 'wi-rain'],
        '504': ['wi-rain', 'wi-rain'],
        '511': ['wi-rain', 'wi-rain'],
        '520': ['wi-rain', 'wi-rain'],
        '521': ['wi-rain', 'wi-rain'],
        '522': ['wi-rain', 'wi-rain'],
        '531': ['wi-rain', 'wi-rain'],

        '600': ['wi-snow', 'wi-snow'],
        '601': ['wi-snow', 'wi-snow'],
        '602': ['wi-snow', 'wi-snow'],
        '611': ['wi-sleet', 'wi-sleet'],
        '612': ['wi-sleet', 'wi-sleet'],
        '615': ['wi-rain-mix', 'wi-rain-mix'],
        '616': ['wi-rain-mix', 'wi-rain-mix'],
        '620': ['wi-rain-mix', 'wi-rain-mix'],
        '621': ['wi-rain-mix', 'wi-rain-mix'],
        '622': ['wi-rain-mix', 'wi-rain-mix'],

        '701': ['wi-fog', 'wi-fog'],
        '711': ['wi-smoke', 'wi-smoke'],
        '721': ['wi-fog', 'wi-fog'],
        '731': ['wi-dust', 'wi-dust'],
        '741': ['wi-fog', 'wi-fog'],
        '751': ['wi-dust', 'wi-dust'],
        '761': ['wi-dust', 'wi-dust'],
        '762': ['wi-volcano', 'wi-volcano'],
        '771': ['wi-strong-wind', 'wi-strong-wind'],
        '781': ['wi-tornado', 'wi-tornado'],

        '800': ['wi-day-sunny', 'wi-night-clear'],
        '801': ['wi-day-sunny-overcast', 'wi-night-partly-cloudy'],
        '802': ['wi-day-cloudy', 'wi-night-cloudy'],
        '803': ['wi-cloudy', 'wi-cloudy'],
        '804': ['wi-cloudy', 'wi-cloudy'],

        '900': ['wi-tornado', 'wi-tornado'],
        '901': ['wi-windy', 'wi-windy'],
        '902': ['wi-hurricane', 'wi-hurricane'],
        '903': ['wi-snowflake-cold', 'wi-snowflake-cold'],
        '904': ['wi-hot', 'wi-hot'],
        '905': ['wi-windy', 'wi-windy'],
        '906': ['wi-hail', 'wi-hail'],

        // TODO better understand and fill proper icons
        '950': ['wi-sunset', 'wi-sunset'],
        '951': ['wi-day-sunny', 'wi-night-clear'],
        '952': ['wi-windy', 'wi-windy'],
        '953': ['wi-windy', 'wi-windy'],
        '954': ['wi-windy', 'wi-windy'],
        '955': ['wi-windy', 'wi-windy'],
        '956': ['wi-windy', 'wi-windy'],
        '957': ['wi-windy', 'wi-windy'],
        '958': ['wi-windy', 'wi-windy'],
        '959': ['wi-windy', 'wi-windy'],
        '960': ['wi-windy', 'wi-windy'],
        '961': ['wi-windy', 'wi-windy'],
        '962': ['wi-windy', 'wi-windy']
    }
}

function getIconCode(iconName, providerId, partOfDay) {
    // dbgprint2("getIconCode")
    // dbgprint("iconName:" + iconName + "\tproviderId:" + providerId + "\tpartOfDay:" + partOfDay)
    var iconCodeParts = null
    if (providerId === 'om') {
        iconCodeParts = WeatherFont.iconNameByOmCode[iconName]
    } else if (providerId === 'owm') {
        iconCodeParts = WeatherFont.iconNameByOwmCode[iconName]
    } else if (providerId === 'metno') {
        iconCodeParts = WeatherFont.iconNameByYrNoCode[iconName]
    }
    if (!iconCodeParts) {
        return '\uf07b'
    }
    return WeatherFont.codeByName[iconCodeParts[partOfDay]]
}

function getIconBottomOffsetEm(iconChar) {
    var metrics = WeatherFont.metricsByCode[iconChar]
    return metrics ? metrics.yMin : 0
}

function getIconWidthEm(iconChar) {
    var metrics = WeatherFont.metricsByCode[iconChar]
    return metrics ? metrics.xMax : 1.0
}

function catmullRomValue(p0, p1, p2, p3, t) {
    var t2 = t * t
    var t3 = t2 * t
    return 0.5 * (
        (2 * p1) +
        (-p0 + p2) * t +
        (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 +
        (-p0 + 3 * p1 - 3 * p2 + p3) * t3
    )
}

function catmullRomDerivative(p0, p1, p2, p3, t) {
    var t2 = t * t
    return 0.5 * (
        (-p0 + p2) +
        2 * (2 * p0 - 5 * p1 + 4 * p2 - p3) * t +
        3 * (-p0 + 3 * p1 - 3 * p2 + p3) * t2
    )
}

// Returns the highest (smallest Y) top edge of a stroked Catmull-Rom curve
// within [xStart, xEnd], matching Qt Quick PathCurve geometry.
function curveTopYForSpan(points, xStart, xEnd, strokeHalfWidth) {
    if (!points || points.length === 0)
        return null
    var halfStroke = strokeHalfWidth || 0
    if (points.length === 1)
        return points[0].y - halfStroke

    var firstX = points[0].x
    var lastX = points[points.length - 1].x
    var spanStart = Math.max(firstX, Math.min(lastX, Math.min(xStart, xEnd)))
    var spanEnd = Math.max(firstX, Math.min(lastX, Math.max(xStart, xEnd)))
    var minTopY = Infinity

    for (var i = 0; i < points.length - 1; i++) {
        var p1 = points[i]
        var p2 = points[i + 1]
        if (p2.x < spanStart || p1.x > spanEnd)
            continue

        var p0 = i > 0 ? points[i - 1] : p1
        var p3 = i + 2 < points.length ? points[i + 2] : p2
        var dx = p2.x - p1.x

        if (dx <= 0) {
            var flatTop = Math.min(p1.y, p2.y) - halfStroke
            if (flatTop < minTopY)
                minTopY = flatTop
            continue
        }

        var tStart = Math.max(0, Math.min(1, (spanStart - p1.x) / dx))
        var tEnd = Math.max(0, Math.min(1, (spanEnd - p1.x) / dx))
        var segPx = (tEnd - tStart) * dx
        var steps = Math.max(4, Math.ceil(segPx / 2))

        for (var s = 0; s <= steps; s++) {
            var t = tStart + (tEnd - tStart) * (s / steps)
            var y = catmullRomValue(p0.y, p1.y, p2.y, p3.y, t)
            var dxdt = catmullRomDerivative(p0.x, p1.x, p2.x, p3.x, t)
            var dydt = catmullRomDerivative(p0.y, p1.y, p2.y, p3.y, t)
            var slope = Math.abs(dxdt) > 1e-6 ? dydt / dxdt : 0
            var topY = y - halfStroke * Math.sqrt(1 + slope * slope)
            if (topY < minTopY)
                minTopY = topY
        }
    }

    return isFinite(minTopY) ? minTopY : null
}

// Positions a weathericons Text item so its bottom-most glyph ink sits exactly
// `padding` pixels above `curveTopY`.
function iconTopYAboveCurve(curveTopY, pixelSize, fontAscent, iconChar, padding) {
    var inkBottomFromTop = fontAscent - getIconBottomOffsetEm(iconChar) * pixelSize
    return curveTopY - padding - inkBottomFromTop
}

function getSunriseIcon() {
    return '\uf052'
}

function getSunsetIcon() {
    return '\uf051'
}
