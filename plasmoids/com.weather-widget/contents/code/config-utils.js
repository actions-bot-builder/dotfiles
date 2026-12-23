function getPlacesArray() {
    var cfgPlaces = plasmoid.configuration.places
    if (!cfgPlaces) return []
    try {
        var parsed = JSON.parse(cfgPlaces)
        return Array.isArray(parsed) ? parsed : []
    } catch (e) {
        return []
    }
}
