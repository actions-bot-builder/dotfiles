#include "project_file.h"

#include <common-qt/ini_document.h>

#include <common-qt/audio_effects.h>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <algorithm>

namespace {

QString encodeDouble(double value) { return QString::number(value, 'g', 17); }

QString encodeDoubles(const QList<double> &values) {
  QStringList parts;
  parts.reserve(values.size());
  for (double value : values) {
    parts.append(encodeDouble(value));
  }
  return parts.join(QLatin1Char(','));
}

QString encodeStretchCurve(const QList<StretchCurveNode> &nodes) {
  QStringList parts;
  parts.reserve(nodes.size());
  for (const StretchCurveNode &node : nodes) {
    parts.append(QStringLiteral("%1:%2:%3")
                     .arg(encodeDouble(node.position), encodeDouble(node.tempoRatio),
                          encodeDouble(node.pitchSemitones)));
  }
  return parts.join(QLatin1Char(';'));
}

QString encodeCustomFades(const QList<ClipFadeRegion> &regions) {
  QStringList parts;
  parts.reserve(regions.size());
  for (const ClipFadeRegion &region : regions) {
    parts.append(QStringLiteral("%1:%2:%3:%4:%5")
                     .arg(region.startFrame)
                     .arg(region.endFrame)
                     .arg(region.fadeIn ? 1 : 0)
                     .arg(static_cast<int>(region.curve))
                     .arg(encodeDouble(region.intensity)));
  }
  return parts.join(QLatin1Char(';'));
}

QString encodeGainRegions(const QList<ClipGainRegion> &regions) {
  QStringList parts;
  parts.reserve(regions.size());
  for (const ClipGainRegion &region : regions) {
    parts.append(QStringLiteral("%1:%2:%3")
                     .arg(encodeDouble(region.start), encodeDouble(region.end),
                          encodeDouble(region.gainDb)));
  }
  return parts.join(QLatin1Char(';'));
}

QString encodeRepairRegions(const QList<ClipRepairRegion> &regions) {
  QStringList parts;
  parts.reserve(regions.size());
  for (const ClipRepairRegion &region : regions) {
    parts.append(QStringLiteral("%1:%2:%3:%4:%5:%6:%7:%8")
                     .arg(encodeDouble(region.start), encodeDouble(region.end),
                          encodeDouble(region.options.ceilingDb))
                     .arg(region.options.declipFlatTops ? 1 : 0)
                     .arg(encodeDouble(region.options.declipSensitivity))
                     .arg(region.options.removeClicks ? 1 : 0)
                     .arg(encodeDouble(region.options.declickSensitivity),
                          encodeDouble(region.options.distortionSmoothing)));
  }
  return parts.join(QLatin1Char(';'));
}

void setError(QString *error, const QString &message) {
  if (error) {
    *error = message;
  }
}

QString storedSourcePath(const QString &path, const ProjectWriteOptions &options) {
  if (path.isEmpty()) {
    return {};
  }
  return options.sourcePathOverrides.value(path, path);
}

QString encodeMetadataProperties(const CommonUi::AudioMetadata &metadata) {
  QJsonObject properties;
  for (auto it = metadata.properties.constBegin(); it != metadata.properties.constEnd(); ++it) {
    QJsonArray values;
    for (const QString &value : it.value()) {
      values.append(value);
    }
    properties.insert(it.key(), values);
  }
  return QString::fromLatin1(QJsonDocument(properties).toJson(QJsonDocument::Compact).toBase64());
}

QString encodeMetadataPictures(const CommonUi::AudioMetadata &metadata) {
  QJsonArray pictures;
  for (const CommonUi::EmbeddedPicture &picture : metadata.pictures) {
    QJsonObject object;
    object.insert(QStringLiteral("data"), QString::fromLatin1(picture.data.toBase64()));
    object.insert(QStringLiteral("mime_type"), picture.mimeType);
    object.insert(QStringLiteral("description"), picture.description);
    object.insert(QStringLiteral("type"), picture.type);
    object.insert(QStringLiteral("width"), picture.width);
    object.insert(QStringLiteral("height"), picture.height);
    object.insert(QStringLiteral("color_depth"), picture.colorDepth);
    object.insert(QStringLiteral("indexed_colors"), picture.indexedColors);
    pictures.append(object);
  }
  return QString::fromLatin1(QJsonDocument(pictures).toJson(QJsonDocument::Compact).toBase64());
}

bool decodeMetadataProperties(const QString &encoded, CommonUi::AudioMetadata *metadata,
                              QString *error) {
  if (!metadata) {
    return false;
  }
  const QJsonDocument document =
      QJsonDocument::fromJson(QByteArray::fromBase64(encoded.toLatin1()));
  if (!document.isObject()) {
    setError(error, QStringLiteral("[project] metadata_properties is not a valid JSON object"));
    return false;
  }
  const QJsonObject properties = document.object();
  for (auto it = properties.constBegin(); it != properties.constEnd(); ++it) {
    if (!it.value().isArray()) {
      setError(error, QStringLiteral("[project] metadata property '%1' is not a value list")
                          .arg(it.key()));
      return false;
    }
    QStringList values;
    for (const QJsonValue &value : it.value().toArray()) {
      if (!value.isString()) {
        setError(error, QStringLiteral("[project] metadata property '%1' contains a non-text value")
                            .arg(it.key()));
        return false;
      }
      values.append(value.toString());
    }
    metadata->setValues(it.key(), values);
  }
  return true;
}

bool decodeMetadataPictures(const QString &encoded, CommonUi::AudioMetadata *metadata,
                            QString *error) {
  if (!metadata) {
    return false;
  }
  const QJsonDocument document =
      QJsonDocument::fromJson(QByteArray::fromBase64(encoded.toLatin1()));
  if (!document.isArray()) {
    setError(error, QStringLiteral("[project] metadata_pictures is not a valid JSON array"));
    return false;
  }

  metadata->pictures.clear();
  for (const QJsonValue &value : document.array()) {
    if (!value.isObject()) {
      setError(error, QStringLiteral("[project] metadata_pictures contains a non-object value"));
      return false;
    }
    const QJsonObject object = value.toObject();
    const QJsonValue dataValue = object.value(QStringLiteral("data"));
    const QJsonValue mimeValue = object.value(QStringLiteral("mime_type"));
    const QJsonValue descriptionValue = object.value(QStringLiteral("description"));
    const QJsonValue typeValue = object.value(QStringLiteral("type"));
    const QJsonValue widthValue = object.value(QStringLiteral("width"));
    const QJsonValue heightValue = object.value(QStringLiteral("height"));
    const QJsonValue colorDepthValue = object.value(QStringLiteral("color_depth"));
    const QJsonValue indexedColorsValue = object.value(QStringLiteral("indexed_colors"));
    if (!dataValue.isString() || !mimeValue.isString() || !descriptionValue.isString() ||
        !typeValue.isDouble() || !widthValue.isDouble() || !heightValue.isDouble() ||
        !colorDepthValue.isDouble() || !indexedColorsValue.isDouble()) {
      setError(error, QStringLiteral("[project] metadata_pictures contains malformed fields"));
      return false;
    }

    CommonUi::EmbeddedPicture picture;
    picture.data = QByteArray::fromBase64(dataValue.toString().toLatin1());
    picture.mimeType = mimeValue.toString();
    picture.description = descriptionValue.toString();
    picture.type = typeValue.toInt();
    picture.width = widthValue.toInt();
    picture.height = heightValue.toInt();
    picture.colorDepth = colorDepthValue.toInt();
    picture.indexedColors = indexedColorsValue.toInt();
    metadata->pictures.append(std::move(picture));
  }
  return true;
}

/// Reads one section's fields, remembering the first malformed value so the
/// caller only has to ask `ok()` once.
class FieldReader {
public:
  FieldReader(const CommonUi::IniDocument &doc, QString section, QString *error)
      : m_doc(doc), m_section(std::move(section)), m_error(error) {}

  QString text(const QString &key, const QString &fallback = QString()) const {
    return m_doc.value(m_section, key, fallback);
  }

  bool flag(const QString &key, bool fallback) { return integer(key, fallback ? 1 : 0) != 0; }

  qint64 integer(const QString &key, qint64 fallback) {
    const QString raw = m_doc.value(m_section, key);
    if (raw.isEmpty()) {
      return fallback;
    }
    bool ok = false;
    const qint64 value = raw.toLongLong(&ok);
    if (!ok) {
      fail(key, raw);
      return fallback;
    }
    return value;
  }

  quint64 uinteger(const QString &key, quint64 fallback) {
    const QString raw = m_doc.value(m_section, key);
    if (raw.isEmpty()) {
      return fallback;
    }
    bool ok = false;
    const quint64 value = raw.toULongLong(&ok);
    if (!ok) {
      fail(key, raw);
      return fallback;
    }
    return value;
  }

  double real(const QString &key, double fallback) {
    const QString raw = m_doc.value(m_section, key);
    if (raw.isEmpty()) {
      return fallback;
    }
    bool ok = false;
    const double value = raw.toDouble(&ok);
    if (!ok) {
      fail(key, raw);
      return fallback;
    }
    return value;
  }

  QList<double> reals(const QString &key, const QList<double> &fallback) {
    const QString raw = m_doc.value(m_section, key);
    if (raw.isEmpty()) {
      return fallback;
    }
    QList<double> values;
    const QStringList parts = raw.split(QLatin1Char(','), Qt::SkipEmptyParts);
    values.reserve(parts.size());
    for (const QString &part : parts) {
      bool ok = false;
      const double value = part.trimmed().toDouble(&ok);
      if (!ok) {
        fail(key, raw);
        return fallback;
      }
      values.append(value);
    }
    return values;
  }

  QList<StretchCurveNode> stretchCurve(const QString &key) {
    const QString raw = m_doc.value(m_section, key);
    QList<StretchCurveNode> nodes;
    if (raw.isEmpty()) {
      return nodes;
    }
    const QStringList parts = raw.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    nodes.reserve(parts.size());
    for (const QString &part : parts) {
      const QStringList fields = part.split(QLatin1Char(':'));
      if (fields.size() != 3) {
        fail(key, raw);
        return {};
      }
      bool okPosition = false;
      bool okTempo = false;
      bool okPitch = false;
      const StretchCurveNode node{fields.at(0).toDouble(&okPosition),
                                  fields.at(1).toDouble(&okTempo),
                                  fields.at(2).toDouble(&okPitch)};
      if (!okPosition || !okTempo || !okPitch) {
        fail(key, raw);
        return {};
      }
      nodes.append(node);
    }
    return nodes;
  }

  QList<ClipGainRegion> gainRegions(const QString &key) {
    const QString raw = m_doc.value(m_section, key);
    QList<ClipGainRegion> regions;
    if (raw.isEmpty()) {
      return regions;
    }
    const QStringList parts = raw.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    regions.reserve(parts.size());
    for (const QString &part : parts) {
      const QStringList fields = part.split(QLatin1Char(':'));
      if (fields.size() != 3) {
        fail(key, raw);
        return {};
      }
      bool okStart = false;
      bool okEnd = false;
      bool okGain = false;
      const ClipGainRegion region{fields.at(0).toDouble(&okStart),
                                  fields.at(1).toDouble(&okEnd),
                                  fields.at(2).toDouble(&okGain)};
      if (!okStart || !okEnd || !okGain) {
        fail(key, raw);
        return {};
      }
      regions.append(region);
    }
    return regions;
  }

  QList<ClipRepairRegion> repairRegions(const QString &key) {
    const QString raw = m_doc.value(m_section, key);
    QList<ClipRepairRegion> regions;
    if (raw.isEmpty()) {
      return regions;
    }
    const QStringList parts = raw.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    regions.reserve(parts.size());
    for (const QString &part : parts) {
      const QStringList fields = part.split(QLatin1Char(':'));
      if (fields.size() != 8) {
        fail(key, raw);
        return {};
      }
      bool okStart = false, okEnd = false, okCeiling = false, okDeclip = false;
      bool okDeclipSens = false, okDeclick = false, okDeclickSens = false, okSmooth = false;
      ClipRepairRegion region;
      region.start = fields.at(0).toDouble(&okStart);
      region.end = fields.at(1).toDouble(&okEnd);
      region.options.ceilingDb = fields.at(2).toDouble(&okCeiling);
      region.options.declipFlatTops = fields.at(3).toInt(&okDeclip) != 0;
      region.options.declipSensitivity = fields.at(4).toDouble(&okDeclipSens);
      region.options.removeClicks = fields.at(5).toInt(&okDeclick) != 0;
      region.options.declickSensitivity = fields.at(6).toDouble(&okDeclickSens);
      region.options.distortionSmoothing = fields.at(7).toDouble(&okSmooth);
      if (!okStart || !okEnd || !okCeiling || !okDeclip || !okDeclipSens ||
          !okDeclick || !okDeclickSens || !okSmooth) {
        fail(key, raw);
        return {};
      }
      regions.append(region);
    }
    return regions;
  }

  QList<ClipFadeRegion> customFades(const QString &key) {
    const QString raw = m_doc.value(m_section, key);
    QList<ClipFadeRegion> regions;
    if (raw.isEmpty()) {
      return regions;
    }
    const QStringList parts = raw.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    regions.reserve(parts.size());
    for (const QString &part : parts) {
      const QStringList fields = part.split(QLatin1Char(':'));
      if (fields.size() != 5) {
        fail(key, raw);
        return {};
      }
      bool okStart = false;
      bool okEnd = false;
      bool okFadeIn = false;
      bool okCurve = false;
      bool okIntensity = false;
      ClipFadeRegion region;
      region.startFrame = fields.at(0).toLongLong(&okStart);
      region.endFrame = fields.at(1).toLongLong(&okEnd);
      region.fadeIn = fields.at(2).toInt(&okFadeIn) != 0;
      const int curve = fields.at(3).toInt(&okCurve);
      region.curve = (curve == static_cast<int>(FadeCurve::EqualPower)) ? FadeCurve::EqualPower
                                                                       : FadeCurve::Linear;
      region.intensity = fields.at(4).toDouble(&okIntensity);
      if (!okStart || !okEnd || !okFadeIn || !okCurve || !okIntensity) {
        fail(key, raw);
        return {};
      }
      regions.append(region);
    }
    return regions;
  }

  bool ok() const { return !m_failed; }

private:
  void fail(const QString &key, const QString &raw) {
    if (!m_failed) {
      m_failed = true;
      setError(m_error, QStringLiteral("[%1] %2: cannot parse \"%3\"")
                            .arg(m_section, key, raw));
    }
  }

  const CommonUi::IniDocument &m_doc;
  QString m_section;
  QString *m_error = nullptr;
  bool m_failed = false;
};

void writeTrack(CommonUi::IniDocument &doc, const AudioTrack &track) {
  const QString section = QStringLiteral("track.%1").arg(track.id);
  doc.setValue(section, QStringLiteral("name"), track.name);
  doc.setValue(section, QStringLiteral("muted"), track.muted ? QStringLiteral("1")
                                                             : QStringLiteral("0"));
  doc.setValue(section, QStringLiteral("preamp_db"), encodeDouble(track.effects.preampDb));
  doc.setValue(section, QStringLiteral("tempo_percent"),
               QString::number(track.effects.tempoPercent));
  doc.setValue(section, QStringLiteral("pitch_percent"),
               QString::number(track.effects.pitchPercent));
  doc.setValue(section, QStringLiteral("eq_gains"), encodeDoubles(track.effects.gains));
}

void writeClip(CommonUi::IniDocument &doc, const AudioClip &clip,
               const ProjectWriteOptions &options) {
  const QString section = QStringLiteral("clip.%1").arg(clip.id);
  doc.setValue(section, QStringLiteral("track"), QString::number(clip.trackId));
  doc.setValue(section, QStringLiteral("name"), clip.name);
  doc.setValue(section, QStringLiteral("source"),
               storedSourcePath(clip.source ? clip.source->filePath : QString(), options));
  doc.setValue(section, QStringLiteral("timeline_start"),
               QString::number(clip.timelineStartFrame));
  doc.setValue(section, QStringLiteral("stack_order"),
               QString::number(clip.stackOrder));
  doc.setValue(section, QStringLiteral("source_start"),
               QString::number(clip.sourceStartFrame));
  doc.setValue(section, QStringLiteral("source_count"),
               QString::number(clip.sourceFrameCount));
  doc.setValue(section, QStringLiteral("gain_db"), encodeDouble(clip.gainDb));
  doc.setValue(section, QStringLiteral("muted"),
               clip.muted ? QStringLiteral("1") : QStringLiteral("0"));
  doc.setValue(section, QStringLiteral("fade_in"), QString::number(clip.fadeInFrames));
  doc.setValue(section, QStringLiteral("fade_out"), QString::number(clip.fadeOutFrames));
  doc.setValue(section, QStringLiteral("fade_in_curve"),
               QString::number(static_cast<int>(clip.fadeInCurve)));
  doc.setValue(section, QStringLiteral("fade_out_curve"),
               QString::number(static_cast<int>(clip.fadeOutCurve)));
  doc.setValue(section, QStringLiteral("fade_in_intensity"),
               encodeDouble(clip.fadeInIntensity));
  doc.setValue(section, QStringLiteral("fade_out_intensity"),
               encodeDouble(clip.fadeOutIntensity));
  doc.setValue(section, QStringLiteral("custom_fades"), encodeCustomFades(clip.customFades));
  doc.setValue(section, QStringLiteral("gain_regions"), encodeGainRegions(clip.gainRegions));
  if (!clip.repairRegions.isEmpty()) {
    doc.setValue(section, QStringLiteral("repair_regions"),
                 encodeRepairRegions(clip.repairRegions));
  }
  doc.setValue(section, QStringLiteral("tempo_ratio"), encodeDouble(clip.tempoRatio));
  doc.setValue(section, QStringLiteral("pitch_semitones"),
               encodeDouble(clip.pitchSemitones));
  doc.setValue(section, QStringLiteral("curve_mode"),
               QString::number(static_cast<int>(clip.activeCurve)));
  doc.setValue(section, QStringLiteral("stretch_curve"),
               encodeStretchCurve(clip.stretchCurve));
}

bool readTrack(const CommonUi::IniDocument &doc, const QString &sectionName, quint64 id, AudioTrack *track,
               QString *error) {
  FieldReader reader(doc, sectionName, error);
  track->id = id;
  track->name = reader.text(QStringLiteral("name"), QStringLiteral("Track %1").arg(id));
  track->muted = reader.flag(QStringLiteral("muted"), false);
  track->effects.preampDb = reader.real(QStringLiteral("preamp_db"), 0.0);
  track->effects.tempoPercent =
      static_cast<int>(reader.integer(QStringLiteral("tempo_percent"), 100));
  track->effects.pitchPercent =
      static_cast<int>(reader.integer(QStringLiteral("pitch_percent"), 0));
  // Older or newer writers may carry a different band count; keep one gain per
  // band this build's equalizer expects.
  QList<double> gains = CommonUi::AudioEffects::flat().gains;
  const QList<double> stored = reader.reals(QStringLiteral("eq_gains"), gains);
  for (int i = 0; i < gains.size() && i < stored.size(); ++i) {
    gains[i] = stored.at(i);
  }
  track->effects.gains = gains;
  return reader.ok();
}

bool readClip(const CommonUi::IniDocument &doc, const QString &sectionName, quint64 id, AudioClip *clip,
              QString *error) {
  FieldReader reader(doc, sectionName, error);
  clip->id = id;
  clip->trackId = reader.uinteger(QStringLiteral("track"), 0);
  clip->name = reader.text(QStringLiteral("name"));
  clip->timelineStartFrame = reader.integer(QStringLiteral("timeline_start"), 0);
  clip->stackOrder = reader.integer(QStringLiteral("stack_order"), 0);
  clip->sourceStartFrame = reader.integer(QStringLiteral("source_start"), 0);
  clip->sourceFrameCount = reader.integer(QStringLiteral("source_count"), 0);
  clip->gainDb = reader.real(QStringLiteral("gain_db"), 0.0);
  clip->muted = reader.flag(QStringLiteral("muted"), false);
  clip->fadeInFrames = reader.integer(QStringLiteral("fade_in"), 0);
  clip->fadeOutFrames = reader.integer(QStringLiteral("fade_out"), 0);
  clip->fadeInCurve =
      reader.integer(QStringLiteral("fade_in_curve"), 0) == static_cast<int>(FadeCurve::EqualPower)
          ? FadeCurve::EqualPower
          : FadeCurve::Linear;
  clip->fadeOutCurve = reader.integer(QStringLiteral("fade_out_curve"), 0) ==
                               static_cast<int>(FadeCurve::EqualPower)
                           ? FadeCurve::EqualPower
                           : FadeCurve::Linear;
  clip->fadeInIntensity = reader.real(QStringLiteral("fade_in_intensity"), 1.0);
  clip->fadeOutIntensity = reader.real(QStringLiteral("fade_out_intensity"), 1.0);
  clip->customFades = reader.customFades(QStringLiteral("custom_fades"));
  clip->gainRegions = reader.gainRegions(QStringLiteral("gain_regions"));
  clip->repairRegions = reader.repairRegions(QStringLiteral("repair_regions"));
  clip->tempoRatio = reader.real(QStringLiteral("tempo_ratio"), 1.0);
  clip->pitchSemitones = reader.real(QStringLiteral("pitch_semitones"), 0.0);
  const qint64 curveMode = reader.integer(QStringLiteral("curve_mode"),
                                          static_cast<int>(CurveMode::None));
  clip->activeCurve = curveMode == static_cast<int>(CurveMode::Pitch)
                          ? CurveMode::Pitch
                          : (curveMode == static_cast<int>(CurveMode::Tempo) ? CurveMode::Tempo
                                                                             : CurveMode::None);
  clip->stretchCurve = reader.stretchCurve(QStringLiteral("stretch_curve"));

  const QString sourcePath = reader.text(QStringLiteral("source"));
  if (sourcePath.isEmpty()) {
    setError(error, QStringLiteral("[%1] has no source audio file").arg(sectionName));
    return false;
  }
  // Placeholder until bindSources() swaps in the decoded audio: the file dialog
  // path survives, the sample data does not exist yet.
  auto placeholder = std::make_shared<AudioSource>();
  placeholder->filePath = sourcePath;
  placeholder->displayName = clip->name.isEmpty() ? QFileInfo(sourcePath).fileName()
                                                  : clip->name;
  clip->source = placeholder;
  return reader.ok();
}

CommonUi::IniDocument buildDocument(const ProjectData &data,
                                          const ProjectWriteOptions &options) {
  CommonUi::IniDocument doc;
  doc.setValue(QStringLiteral("project"), QStringLiteral("app"), QStringLiteral("audioeditor"));
  doc.setValue(QStringLiteral("project"), QStringLiteral("format_version"),
               QString::number(ProjectFile::kFormatVersion));
  doc.setValue(QStringLiteral("project"), QStringLiteral("sample_rate"),
               QString::number(data.sampleRate));
  doc.setValue(QStringLiteral("project"), QStringLiteral("next_track_id"),
               QString::number(data.nextTrackId));
  doc.setValue(QStringLiteral("project"), QStringLiteral("next_clip_id"),
               QString::number(data.nextClipId));
  doc.setValue(QStringLiteral("project"), QStringLiteral("embed_audio"),
               data.embeddedAudio ? QStringLiteral("1") : QStringLiteral("0"));
  doc.setValue(QStringLiteral("project"), QStringLiteral("primary_source"),
               storedSourcePath(data.primarySourcePath, options));
  doc.setValue(QStringLiteral("project"), QStringLiteral("metadata_source"),
               storedSourcePath(data.metadataSourcePath, options));
  doc.setValue(QStringLiteral("project"), QStringLiteral("clipping_policy"),
               QString::number(std::clamp(data.clippingPolicy, 0, 2)));
  doc.setValue(QStringLiteral("project"), QStringLiteral("has_export_settings"),
               QStringLiteral("1"));
  doc.setValue(QStringLiteral("project"), QStringLiteral("export_bit_depth"),
               QString::number(data.exportBitDepth));
  doc.setValue(QStringLiteral("project"), QStringLiteral("has_metadata_snapshot"),
               data.hasMetadataSnapshot ? QStringLiteral("1") : QStringLiteral("0"));
  if (data.hasMetadataSnapshot) {
    doc.setValue(QStringLiteral("project"), QStringLiteral("metadata_properties"),
                 encodeMetadataProperties(data.metadataSnapshot));
    doc.setValue(QStringLiteral("project"), QStringLiteral("metadata_pictures"),
                 encodeMetadataPictures(data.metadataSnapshot));
  }
  for (const AudioTrack &track : data.state.tracks) {
    writeTrack(doc, track);
  }
  for (const AudioClip &clip : data.state.clips) {
    writeClip(doc, clip, options);
  }
  return doc;
}

bool readDocument(const CommonUi::IniDocument &doc, ProjectData *out, QString *error) {
  if (!doc.hasSection(QStringLiteral("project"))) {
    setError(error, QStringLiteral("not an audio editor project (missing [project])"));
    return false;
  }
  FieldReader project(doc, QStringLiteral("project"), error);
  const QString app = project.text(QStringLiteral("app"), QStringLiteral("audioeditor"));
  if (app != QStringLiteral("audioeditor")) {
    setError(error, QStringLiteral("not an audio editor project (app=%1)").arg(app));
    return false;
  }
  ProjectData data;
  const qint64 version =
      project.integer(QStringLiteral("format_version"), ProjectFile::kFormatVersion);
  if (!project.ok()) {
    return false;
  }
  if (version != ProjectFile::kFormatVersion) {
    setError(error, QStringLiteral("unsupported project format version %1").arg(version));
    return false;
  }
  data.embeddedAudio = project.flag(QStringLiteral("embed_audio"), false);
  data.sampleRate = static_cast<int>(project.integer(QStringLiteral("sample_rate"), 48000));
  data.nextTrackId = project.uinteger(QStringLiteral("next_track_id"), 1);
  data.nextClipId = project.uinteger(QStringLiteral("next_clip_id"), 1);
  data.primarySourcePath = project.text(QStringLiteral("primary_source"));
  data.metadataSourcePath = project.text(QStringLiteral("metadata_source"));
  data.clippingPolicy = static_cast<int>(
      std::clamp<qint64>(project.integer(QStringLiteral("clipping_policy"), 0), 0, 2));
  data.hasExportSettings = project.flag(QStringLiteral("has_export_settings"), true);
  const qint64 storedBitDepth = project.integer(QStringLiteral("export_bit_depth"), 0);
  data.exportBitDepth = (storedBitDepth == 16 || storedBitDepth == 24 || storedBitDepth == 32)
                            ? static_cast<int>(storedBitDepth)
                            : 0;
  data.hasMetadataSnapshot = project.flag(QStringLiteral("has_metadata_snapshot"), false);
  const QString encodedMetadataPictures = project.text(QStringLiteral("metadata_pictures"));
  data.hasMetadataPicturesSnapshot = !encodedMetadataPictures.isEmpty();
  if (data.hasMetadataSnapshot &&
      !decodeMetadataProperties(project.text(QStringLiteral("metadata_properties")),
                                &data.metadataSnapshot, error)) {
    return false;
  }
  if (data.hasMetadataSnapshot && data.hasMetadataPicturesSnapshot &&
      !decodeMetadataPictures(encodedMetadataPictures, &data.metadataSnapshot, error)) {
    return false;
  }
  if (!project.ok()) {
    return false;
  }
  data.sampleRate = std::clamp(data.sampleRate, 8000, 192000);

  for (const QString &section : doc.sectionNames()) {
    if (section.startsWith(QStringLiteral("track."))) {
      bool idOk = false;
      const quint64 id = section.mid(6).toULongLong(&idOk);
      if (!idOk || id == 0) {
        setError(error, QStringLiteral("invalid track section name \"%1\"").arg(section));
        return false;
      }
      AudioTrack track;
      if (!readTrack(doc, section, id, &track, error)) {
        return false;
      }
      data.state.tracks.append(track);
    } else if (section.startsWith(QStringLiteral("clip."))) {
      bool idOk = false;
      const quint64 id = section.mid(5).toULongLong(&idOk);
      if (!idOk || id == 0) {
        setError(error, QStringLiteral("invalid clip section name \"%1\"").arg(section));
        return false;
      }
      AudioClip clip;
      if (!readClip(doc, section, id, &clip, error)) {
        return false;
      }
      data.state.clips.append(clip);
    }
  }

  if (data.embeddedAudio) {
    for (const AudioClip &clip : data.state.clips) {
      const QString path = clip.source ? clip.source->filePath : QString();
      if (!ProjectFile::isSafeEmbeddedSourcePath(path)) {
        setError(error, QStringLiteral("[%1] source \"%2\" is not a safe archive-relative audio path")
                            .arg(QStringLiteral("clip.%1").arg(clip.id), path));
        return false;
      }
    }
    if (!data.primarySourcePath.isEmpty() &&
        !ProjectFile::isSafeEmbeddedSourcePath(data.primarySourcePath)) {
      setError(error, QStringLiteral("[project] primary_source \"%1\" is not a safe "
                                     "archive-relative audio path")
                          .arg(data.primarySourcePath));
      return false;
    }
  }

  if (out) {
    *out = std::move(data);
  }
  return true;
}

} // namespace

QString ProjectFile::fileDialogFilter() {
  return QStringLiteral("Audio Editor Project (*.mue)");
}

bool ProjectFile::isProjectFilePath(const QString &filePath) {
  return QFileInfo(filePath).suffix().compare(QStringLiteral("mue"), Qt::CaseInsensitive) == 0;
}

bool ProjectFile::isSafeEmbeddedSourcePath(const QString &path) {
  if (path.isEmpty() || !path.startsWith(QStringLiteral("audio/"))) {
    return false;
  }
  if (QDir::isAbsolutePath(path) || path.startsWith(QLatin1Char('/')) ||
      path.startsWith(QLatin1Char('\\')) || path.contains(QLatin1Char('\\'))) {
    return false;
  }
  const QString clean = QDir::cleanPath(path);
  return clean == path && clean != QStringLiteral("..") &&
         !clean.startsWith(QStringLiteral("../"));
}

QString ProjectFile::serialize(const ProjectData &data, const ProjectWriteOptions &options) {
  return buildDocument(data, options).serialize();
}

bool ProjectFile::readText(const QString &text, ProjectData *out, QString *error) {
  QString parseError;
  const CommonUi::IniDocument doc = CommonUi::IniDocument::parse(text, &parseError);
  if (!parseError.isEmpty()) {
    setError(error, parseError);
    return false;
  }
  return readDocument(doc, out, error);
}

bool ProjectFile::write(const QString &filePath, const ProjectData &data, QString *error) {
  return write(filePath, data, ProjectWriteOptions{}, error);
}

bool ProjectFile::write(const QString &filePath, const ProjectData &data,
                        const ProjectWriteOptions &options, QString *error) {
  if (data.embeddedAudio) {
    setError(error, QStringLiteral("projects with embedded audio must be written as a .mue archive"));
    return false;
  }
  return buildDocument(data, options).writeFile(filePath, error);
}

bool ProjectFile::read(const QString &filePath, ProjectData *out, QString *error) {
  CommonUi::IniDocument doc;
  if (!CommonUi::IniDocument::readFile(filePath, &doc, error)) {
    return false;
  }
  ProjectData data;
  if (!readDocument(doc, &data, error)) {
    return false;
  }
  if (data.embeddedAudio) {
    setError(error, QStringLiteral("project contains embedded audio; open its .mue archive "
                                   "instead of the extracted project.conf"));
    return false;
  }
  if (out) {
    *out = std::move(data);
  }
  return true;
}

QStringList ProjectFile::sourcePaths(const TimelineState &state) {
  QStringList paths;
  for (const AudioClip &clip : state.clips) {
    const QString path = clip.source ? clip.source->filePath : QString();
    if (!path.isEmpty() && !paths.contains(path)) {
      paths.append(path);
    }
  }
  return paths;
}

bool ProjectFile::bindSources(
    TimelineState *state, const QHash<QString, std::shared_ptr<const AudioSource>> &sources,
    QString *error) {
  if (!state) {
    return false;
  }
  for (AudioClip &clip : state->clips) {
    const QString path = clip.source ? clip.source->filePath : QString();
    if (path.isEmpty()) {
      setError(error, QStringLiteral("clip \"%1\" has no source audio file").arg(clip.name));
      return false;
    }
    const auto it = sources.constFind(path);
    if (it == sources.constEnd() || !it.value()) {
      setError(error, QStringLiteral("no decoded audio for \"%1\"").arg(path));
      return false;
    }
    clip.source = it.value();
    // The project remembers the slice it was saved with, but the file behind it
    // may since have been replaced by a shorter one. Clamp to what was actually
    // decoded: everything downstream (mixing, export, Rubber Band) trusts this
    // slice to be inside the PCM.
    const qint64 totalFrames = clip.source->totalFrames();
    if (totalFrames <= 0) {
      setError(error, QStringLiteral("decoded audio for \"%1\" is empty").arg(path));
      return false;
    }
    clip.sourceStartFrame = std::clamp<qint64>(clip.sourceStartFrame, 0, totalFrames - 1);
    clip.sourceFrameCount =
        std::clamp<qint64>(clip.sourceFrameCount, 1, totalFrames - clip.sourceStartFrame);
    clip.stretchedSamples.reset();
    clip.stretchedPeaks.reset();
    clip.repairedSamples.reset();
    clip.repairedPeaks.reset();
    clip.stretchPending = clip.hasStretch();
  }
  return true;
}
