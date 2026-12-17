cmake_minimum_required(VERSION 3.16)

project(QtOpenAPIClient)

set(CMAKE_AUTOMOC ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Network Gui)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Network Gui)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

add_library(${PROJECT_NAME}
  OAIAiringEpisode.h
  OAIAnimeAiringSchedule.h
  OAIAnimeRecommendation.h
  OAIAnimeSearchResult.h
  OAIApiError.h
  OAIBatchUpdatePreview.h
  OAIBatchUpdateShowsInput.h
  OAIBookSearchResult.h
  OAICheckWatchOrdersInput.h
  OAICreateItemInput.h
  OAICreatePlaylistInput.h
  OAIDerivedEvaluation.h
  OAIGameSearchResult.h
  OAIHealthInfo.h
  OAIHealthJob.h
  OAIImdbPoster.h
  OAIImdbSearchResult.h
  OAILANPeer.h
  OAILANStatus.h
  OAIMaintenanceAccepted.h
  OAIMediaItem.h
  OAIMetadataPreview.h
  OAIPatchItemInput.h
  OAIPingInfo.h
  OAIPlaybackReport.h
  OAIPlaybackResult.h
  OAIPlaylist.h
  OAIPlaylistList.h
  OAIReadingSearchResult.h
  OAIRelatedItem.h
  OAIRelatedTitle.h
  OAIRevisionInfo.h
  OAISeriesGraphEpisode.h
  OAISeriesGraphOverride.h
  OAISeriesGraphOverrides.h
  OAISeriesGraphSearchResult.h
  OAISeriesGraphSeason.h
  OAISeriesGraphSeries.h
  OAISeriesGraphShow.h
  OAISetBacklogInput.h
  OAISetLANServingInput.h
  OAISetPlaylistItemsInput.h
  OAISetProgressInput.h
  OAISetWatchOrderEntryWatchedInput.h
  OAIStatusInfo.h
  OAITorrentAddInput.h
  OAITorrentErrorResponse.h
  OAITorrentFileStatus.h
  OAITorrentSearchResponse.h
  OAITorrentSearchResult.h
  OAITorrentStatus.h
  OAITorrentStatusList.h
  OAITorrentUploadInput.h
  OAIUntrackedMediaEntry.h
  OAIUpdateNotes_request.h
  OAIUpdateTags_request.h
  OAIUpdatedCount.h
  OAIVersionInfo.h
  OAIViewHistoryEntry.h
  OAIWatchOrderPatchInput.h
  OAIWatchOrderRecord.h
  OAIWatchOrderStoredEntry.h
  OAIDefaultApi.h
  OAIHelpers.h
  OAIHttpRequest.h
  OAIObject.h
  OAIEnum.h
  OAIHttpFileElement.h
  OAIServerConfiguration.h
  OAIServerVariable.h
  OAIOauth.h
  OAIAiringEpisode.cpp
  OAIAnimeAiringSchedule.cpp
  OAIAnimeRecommendation.cpp
  OAIAnimeSearchResult.cpp
  OAIApiError.cpp
  OAIBatchUpdatePreview.cpp
  OAIBatchUpdateShowsInput.cpp
  OAIBookSearchResult.cpp
  OAICheckWatchOrdersInput.cpp
  OAICreateItemInput.cpp
  OAICreatePlaylistInput.cpp
  OAIDerivedEvaluation.cpp
  OAIGameSearchResult.cpp
  OAIHealthInfo.cpp
  OAIHealthJob.cpp
  OAIImdbPoster.cpp
  OAIImdbSearchResult.cpp
  OAILANPeer.cpp
  OAILANStatus.cpp
  OAIMaintenanceAccepted.cpp
  OAIMediaItem.cpp
  OAIMetadataPreview.cpp
  OAIPatchItemInput.cpp
  OAIPingInfo.cpp
  OAIPlaybackReport.cpp
  OAIPlaybackResult.cpp
  OAIPlaylist.cpp
  OAIPlaylistList.cpp
  OAIReadingSearchResult.cpp
  OAIRelatedItem.cpp
  OAIRelatedTitle.cpp
  OAIRevisionInfo.cpp
  OAISeriesGraphEpisode.cpp
  OAISeriesGraphOverride.cpp
  OAISeriesGraphOverrides.cpp
  OAISeriesGraphSearchResult.cpp
  OAISeriesGraphSeason.cpp
  OAISeriesGraphSeries.cpp
  OAISeriesGraphShow.cpp
  OAISetBacklogInput.cpp
  OAISetLANServingInput.cpp
  OAISetPlaylistItemsInput.cpp
  OAISetProgressInput.cpp
  OAISetWatchOrderEntryWatchedInput.cpp
  OAIStatusInfo.cpp
  OAITorrentAddInput.cpp
  OAITorrentErrorResponse.cpp
  OAITorrentFileStatus.cpp
  OAITorrentSearchResponse.cpp
  OAITorrentSearchResult.cpp
  OAITorrentStatus.cpp
  OAITorrentStatusList.cpp
  OAITorrentUploadInput.cpp
  OAIUntrackedMediaEntry.cpp
  OAIUpdateNotes_request.cpp
  OAIUpdateTags_request.cpp
  OAIUpdatedCount.cpp
  OAIVersionInfo.cpp
  OAIViewHistoryEntry.cpp
  OAIWatchOrderPatchInput.cpp
  OAIWatchOrderRecord.cpp
  OAIWatchOrderStoredEntry.cpp
  OAIDefaultApi.cpp
  OAIHelpers.cpp
  OAIHttpRequest.cpp
  OAIHttpFileElement.cpp
  OAIOauth.cpp
  )

target_include_directories(${PROJECT_NAME}
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_link_libraries(${PROJECT_NAME}
    PUBLIC
        Qt${QT_VERSION_MAJOR}::Core
        Qt${QT_VERSION_MAJOR}::Network
        Qt${QT_VERSION_MAJOR}::Gui

)

configure_package_config_file(${CMAKE_CURRENT_SOURCE_DIR}/Config.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}Config.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/${PROJECT_NAME}"
)

install(
    TARGETS ${PROJECT_NAME}
    EXPORT ${PROJECT_NAME}Targets
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/${PROJECT_NAME}"
)

install(
    FILES ${HEADER_FILES}
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/${PROJECT_NAME}
)

install(
    FILES "${CMAKE_CURRENT_BINARY_DIR}/${PROJECT_NAME}Config.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/${PROJECT_NAME}
)

install(
    EXPORT ${PROJECT_NAME}Targets
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/${PROJECT_NAME}
)
