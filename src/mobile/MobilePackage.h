// A read-only export of a recipe plus its exact local playback dependencies.
// This container is versioned independently of the .transition document.
#pragma once
#include "analysis/TrackData.h"
#include "transitions/Transition.h"
#include <QJsonObject>
#include <array>

namespace gvt {
bool mobileNeedsStems(const GvtFile&, Role);
QJsonObject mobileTrackProfile(const TrackData&);
bool mobileReadProfile(const QJsonObject&, TrackData&, QString* error);
// Destination must be a NEW directory. Never modifies source files or caches.
bool exportMobilePackage(const GvtFile&, const std::array<TrackDataPtr, 2>&,
                         const QString& destination, const QString& stemsRoot,
                         const std::array<bool, 2>& keyLock,
                         const std::array<double, 2>& trim, QString* error);
// Validate every named file, its size and SHA-256 before any decoder is opened.
bool validateMobilePackage(const QString& directory, QJsonObject& manifest,
                           QString* error);
} // namespace gvt
