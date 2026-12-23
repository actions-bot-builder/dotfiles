#include "common-qt/audio_metadata_io.h"

#include <common-qt/prelude.h>
#include <QCryptographicHash>

#include <taglib/attachedpictureframe.h>
#include <taglib/audioproperties.h>
#include <taglib/fileref.h>
#include <taglib/flacfile.h>
#include <taglib/flacpicture.h>
#include <taglib/id3v2tag.h>
#include <taglib/mp4coverart.h>
#include <taglib/mp4file.h>
#include <taglib/mp4tag.h>
#include <taglib/mpegfile.h>
#include <taglib/opusfile.h>
#include <taglib/tpropertymap.h>
#include <taglib/tdebuglistener.h>
#include <taglib/vorbisfile.h>
#include <taglib/wavfile.h>
#include <taglib/xiphcomment.h>

namespace CommonUi::AudioMetadataIo {

namespace {

class DiscardTagLibDebugListener final : public TagLib::DebugListener {
public:
  void printMessage(const TagLib::String &) override {}
};

QString fromTagLibString(const TagLib::String &str) {
  return QString::fromUtf8(str.toCString(true));
}

TagLib::String toTagLibString(const QString &str) {
  const QByteArray utf8 = str.toUtf8();
  return TagLib::String(utf8.constData(), TagLib::String::UTF8);
}

QByteArray fromByteVector(const TagLib::ByteVector &vec) {
  return QByteArray(vec.data(), static_cast<int>(vec.size()));
}

TagLib::ByteVector toByteVector(const QByteArray &bytes) {
  return TagLib::ByteVector(bytes.constData(), static_cast<unsigned int>(bytes.size()));
}

QString containerKind(const QString &filePath) {
  return QFileInfo(filePath).suffix().trimmed().toLower();
}

void readPropertyMap(const TagLib::PropertyMap &props, AudioMetadata *out) {
  for (auto it = props.begin(); it != props.end(); ++it) {
    const QString key = fromTagLibString(it->first).trimmed().toUpper();
    if (key.isEmpty() || key == QLatin1String("METADATA_BLOCK_PICTURE")) {
      continue;
    }
    QStringList vals;
    vals.reserve(static_cast<qsizetype>(it->second.size()));
    for (const TagLib::String &val : it->second) {
      vals.append(fromTagLibString(val));
    }
    if (!vals.isEmpty()) {
      out->properties.insert(key, vals);
    }
  }
}

void readXiphComment(const TagLib::Ogg::XiphComment *xiph, AudioMetadata *out) {
  if (!xiph) {
    return;
  }
  const TagLib::Ogg::FieldListMap &fields = xiph->fieldListMap();
  for (auto it = fields.begin(); it != fields.end(); ++it) {
    const QString key = fromTagLibString(it->first).trimmed().toUpper();
    if (key.isEmpty() || key == QLatin1String("METADATA_BLOCK_PICTURE")) {
      continue;
    }
    QStringList vals;
    vals.reserve(static_cast<qsizetype>(it->second.size()));
    for (const TagLib::String &val : it->second) {
      vals.append(fromTagLibString(val));
    }
    if (!vals.isEmpty()) {
      out->properties.insert(key, vals);
    }
  }
}

EmbeddedPicture fromFlacPicture(const TagLib::FLAC::Picture *pic) {
  EmbeddedPicture ep;
  if (!pic) {
    return ep;
  }
  ep.data = fromByteVector(pic->data());
  ep.mimeType = fromTagLibString(pic->mimeType());
  if (ep.mimeType.isEmpty() && !ep.data.isEmpty()) {
    ep.mimeType = AudioMetadataUtils::detectImageMimeType(ep.data);
  }
  ep.description = fromTagLibString(pic->description());
  ep.type = static_cast<int>(pic->type());
  ep.width = pic->width();
  ep.height = pic->height();
  ep.colorDepth = pic->colorDepth();
  ep.indexedColors = pic->numColors();
  return ep;
}

TagLib::FLAC::Picture *toFlacPicture(const EmbeddedPicture &ep, QString *error) {
  QString mime = ep.mimeType;
  if (mime.isEmpty()) {
    mime = AudioMetadataUtils::detectImageMimeType(ep.data);
  }
  if (!mime.startsWith(QLatin1String("image/"))) {
    if (error) {
      *error = QStringLiteral("Invalid or missing picture MIME type");
    }
    return nullptr;
  }
  auto *pic = new TagLib::FLAC::Picture;
  pic->setData(toByteVector(ep.data));
  pic->setMimeType(toTagLibString(mime));
  pic->setDescription(toTagLibString(ep.description));
  pic->setType(TagLib::FLAC::Picture::typeFromUInt(static_cast<unsigned int>(std::max(0, ep.type))));
  pic->setWidth(std::max(0, ep.width));
  pic->setHeight(std::max(0, ep.height));
  pic->setColorDepth(std::max(0, ep.colorDepth));
  pic->setNumColors(std::max(0, ep.indexedColors));
  return pic;
}

QList<EmbeddedPicture> readId3Pictures(const TagLib::ID3v2::Tag *tag) {
  QList<EmbeddedPicture> list;
  if (!tag) {
    return list;
  }
  const auto &frames = tag->frameListMap()["APIC"];
  for (TagLib::ID3v2::Frame *frame : frames) {
    auto *pic = dynamic_cast<TagLib::ID3v2::AttachedPictureFrame *>(frame);
    if (!pic || pic->picture().isEmpty()) {
      continue;
    }
    EmbeddedPicture ep;
    ep.data = fromByteVector(pic->picture());
    ep.mimeType = fromTagLibString(pic->mimeType());
    if (ep.mimeType.isEmpty()) {
      ep.mimeType = AudioMetadataUtils::detectImageMimeType(ep.data);
    }
    ep.description = fromTagLibString(pic->description());
    ep.type = static_cast<int>(pic->type());
    AudioMetadataUtils::populateImageDimensions(&ep);
    list.append(std::move(ep));
  }
  return list;
}

bool writeId3Pictures(TagLib::ID3v2::Tag *tag, const QList<EmbeddedPicture> &pictures,
                      QStringList *unsupportedFields) {
  if (!tag) {
    return false;
  }
  tag->removeFrames("APIC");
  for (const EmbeddedPicture &ep : pictures) {
    if (ep.data.isEmpty()) {
      continue;
    }
    QString mime = ep.mimeType;
    if (mime.isEmpty()) {
      mime = AudioMetadataUtils::detectImageMimeType(ep.data);
    }
    if (!mime.startsWith(QLatin1String("image/"))) {
      if (unsupportedFields) {
        unsupportedFields->append(QStringLiteral("PICTURE_INVALID_MIME"));
      }
      continue;
    }
    if (unsupportedFields &&
        (ep.width > 0 || ep.height > 0 || ep.colorDepth > 0 || ep.indexedColors > 0)) {
      // ID3v2 APIC does not encode FLAC image dimension fields in its frame header,
      // though image bytes, MIME, type, and description are preserved verbatim.
    }
    auto *frame = new TagLib::ID3v2::AttachedPictureFrame;
    frame->setTextEncoding(TagLib::String::UTF8);
    frame->setMimeType(toTagLibString(mime));
    frame->setType(TagLib::ID3v2::AttachedPictureFrame::typeFromUInt(
        static_cast<unsigned int>(std::max(0, ep.type))));
    frame->setDescription(toTagLibString(ep.description));
    frame->setPicture(toByteVector(ep.data));
    tag->addFrame(frame);
  }
  return true;
}

TagLib::PropertyMap toTagLibPropertyMap(const AudioMetadata &metadata) {
  TagLib::PropertyMap map;
  for (auto it = metadata.properties.constBegin(); it != metadata.properties.constEnd(); ++it) {
    const QString key = it.key().trimmed().toUpper();
    if (key.isEmpty() || it.value().isEmpty()) {
      continue;
    }
    TagLib::StringList list;
    for (const QString &v : it.value()) {
      list.append(toTagLibString(v));
    }
    if (!list.isEmpty()) {
      map.insert(toTagLibString(key), list);
    }
  }
  return map;
}

void collectRejectedProperties(const TagLib::PropertyMap &rejected, QStringList *unsupported) {
  if (!unsupported) {
    return;
  }
  for (auto it = rejected.begin(); it != rejected.end(); ++it) {
    const QString k = fromTagLibString(it->first).trimmed().toUpper();
    if (!k.isEmpty() && !unsupported->contains(k)) {
      unsupported->append(k);
    }
  }
  for (const TagLib::String &item : rejected.unsupportedData()) {
    const QString k = fromTagLibString(item).trimmed();
    if (!k.isEmpty() && !unsupported->contains(k)) {
      unsupported->append(k);
    }
  }
}

void writeXiphCommentFields(TagLib::Ogg::XiphComment *xiph, const AudioMetadata &metadata,
                            QStringList *unsupported) {
  if (!xiph) {
    return;
  }
  xiph->removeAllFields();
  for (auto it = metadata.properties.constBegin(); it != metadata.properties.constEnd(); ++it) {
    const QString key = it.key().trimmed().toUpper();
    if (key.isEmpty() || key == QLatin1String("METADATA_BLOCK_PICTURE")) {
      continue;
    }
    const TagLib::String tlKey = toTagLibString(key);
    if (!TagLib::Ogg::XiphComment::checkKey(tlKey)) {
      if (unsupported && !unsupported->contains(key)) {
        unsupported->append(key);
      }
      continue;
    }
    for (const QString &val : it.value()) {
      xiph->addField(tlKey, toTagLibString(val), false);
    }
  }
}

QString mp4CoverFormatMime(TagLib::MP4::CoverArt::Format fmt) {
  switch (fmt) {
  case TagLib::MP4::CoverArt::PNG:
    return QStringLiteral("image/png");
  case TagLib::MP4::CoverArt::BMP:
    return QStringLiteral("image/bmp");
  case TagLib::MP4::CoverArt::GIF:
    return QStringLiteral("image/gif");
  case TagLib::MP4::CoverArt::JPEG:
  default:
    return QStringLiteral("image/jpeg");
  }
}

TagLib::MP4::CoverArt::Format mp4CoverFormatFromMime(const QString &mime) {
  const QString lower = mime.trimmed().toLower();
  if (lower == QLatin1String("image/jpeg") || lower == QLatin1String("image/jpg")) {
    return TagLib::MP4::CoverArt::JPEG;
  }
  if (lower == QLatin1String("image/png")) {
    return TagLib::MP4::CoverArt::PNG;
  }
  if (lower == QLatin1String("image/bmp")) {
    return TagLib::MP4::CoverArt::BMP;
  }
  if (lower == QLatin1String("image/gif")) {
    return TagLib::MP4::CoverArt::GIF;
  }
  return TagLib::MP4::CoverArt::Unknown;
}

bool writeMp4Pictures(TagLib::MP4::Tag *tag, const QList<EmbeddedPicture> &pictures,
                      QStringList *unsupported) {
  if (!tag) {
    return false;
  }
  if (pictures.isEmpty()) {
    tag->removeItem("covr");
    return true;
  }
  TagLib::MP4::CoverArtList covers;
  for (const EmbeddedPicture &ep : pictures) {
    if (ep.data.isEmpty()) {
      continue;
    }
    QString mime = ep.mimeType;
    if (mime.isEmpty()) {
      mime = AudioMetadataUtils::detectImageMimeType(ep.data);
    }
    const TagLib::MP4::CoverArt::Format fmt = mp4CoverFormatFromMime(mime);
    if (fmt == TagLib::MP4::CoverArt::Unknown) {
      if (unsupported && !unsupported->contains(QStringLiteral("PICTURE_FORMAT"))) {
        unsupported->append(QStringLiteral("PICTURE_FORMAT"));
      }
      continue;
    }
    if (unsupported) {
      if (ep.type != EmbeddedPicture::kTypeFrontCover && ep.type != EmbeddedPicture::kTypeOther &&
          !unsupported->contains(QStringLiteral("PICTURE_TYPE"))) {
        unsupported->append(QStringLiteral("PICTURE_TYPE"));
      }
      if (!ep.description.isEmpty() &&
          !unsupported->contains(QStringLiteral("PICTURE_DESCRIPTION"))) {
        unsupported->append(QStringLiteral("PICTURE_DESCRIPTION"));
      }
    }
    covers.append(TagLib::MP4::CoverArt(fmt, toByteVector(ep.data)));
  }
  if (covers.isEmpty()) {
    tag->removeItem("covr");
  } else {
    tag->setItem("covr", TagLib::MP4::Item(covers));
  }
  return true;
}

AudioMetadataWriteResult writeMetadataDirect(const QString &filePath,
                                             const AudioMetadata &metadata) {
  AudioMetadataWriteResult result;
  if (filePath.isEmpty() || !QFileInfo::exists(filePath)) {
    result.error = QStringLiteral("File does not exist: %1").arg(filePath);
    return result;
  }

  const QByteArray encoded = QFile::encodeName(filePath);
  const QString ext = containerKind(filePath);

  if (ext == QLatin1String("flac")) {
    TagLib::FLAC::File flac(encoded.constData());
    if (!flac.isValid()) {
      result.error = QStringLiteral("Invalid FLAC file: %1").arg(filePath);
      return result;
    }
    TagLib::Ogg::XiphComment *xiph = flac.xiphComment(true);
    if (!xiph) {
      result.error = QStringLiteral("Could not create FLAC Vorbis comment block");
      return result;
    }
    writeXiphCommentFields(xiph, metadata, &result.unsupportedFields);
    flac.removePictures();
    for (const EmbeddedPicture &ep : metadata.pictures) {
      if (ep.data.isEmpty()) {
        continue;
      }
      QString picErr;
      TagLib::FLAC::Picture *pic = toFlacPicture(ep, &picErr);
      if (!pic) {
        result.unsupportedFields.append(QStringLiteral("PICTURE"));
        continue;
      }
      flac.addPicture(pic);
    }
    if (!flac.save()) {
      result.error = QStringLiteral("Failed to save FLAC metadata to %1").arg(filePath);
      return result;
    }
    result.ok = true;
    return result;
  }

  if (ext == QLatin1String("mp3")) {
    TagLib::MPEG::File mp3(encoded.constData());
    if (!mp3.isValid()) {
      result.error = QStringLiteral("Invalid MP3 file: %1").arg(filePath);
      return result;
    }
    const TagLib::PropertyMap rejected = mp3.setProperties(toTagLibPropertyMap(metadata));
    collectRejectedProperties(rejected, &result.unsupportedFields);
    TagLib::ID3v2::Tag *id3 = mp3.ID3v2Tag(!metadata.pictures.isEmpty());
    if (id3) {
      writeId3Pictures(id3, metadata.pictures, &result.unsupportedFields);
    } else if (!metadata.pictures.isEmpty()) {
      result.unsupportedFields.append(QStringLiteral("PICTURE"));
    }
    if (!mp3.save()) {
      result.error = QStringLiteral("Failed to save MP3 metadata to %1").arg(filePath);
      return result;
    }
    result.ok = true;
    return result;
  }

  if (ext == QLatin1String("m4a") || ext == QLatin1String("mp4") || ext == QLatin1String("aac")) {
    TagLib::MP4::File mp4(encoded.constData());
    if (!mp4.isValid() || !mp4.tag()) {
      result.error = QStringLiteral("Invalid MP4/M4A file: %1").arg(filePath);
      return result;
    }
    const TagLib::PropertyMap rejected = mp4.setProperties(toTagLibPropertyMap(metadata));
    collectRejectedProperties(rejected, &result.unsupportedFields);
    writeMp4Pictures(mp4.tag(), metadata.pictures, &result.unsupportedFields);
    if (!mp4.save()) {
      result.error = QStringLiteral("Failed to save MP4 metadata to %1").arg(filePath);
      return result;
    }
    result.ok = true;
    return result;
  }

  if (ext == QLatin1String("ogg")) {
    TagLib::Ogg::Vorbis::File ogg(encoded.constData());
    if (!ogg.isValid() || !ogg.tag()) {
      result.error = QStringLiteral("Invalid Ogg Vorbis file: %1").arg(filePath);
      return result;
    }
    writeXiphCommentFields(ogg.tag(), metadata, &result.unsupportedFields);
    ogg.tag()->removeAllPictures();
    for (const EmbeddedPicture &ep : metadata.pictures) {
      if (ep.data.isEmpty()) {
        continue;
      }
      QString picErr;
      TagLib::FLAC::Picture *pic = toFlacPicture(ep, &picErr);
      if (!pic) {
        result.unsupportedFields.append(QStringLiteral("PICTURE"));
        continue;
      }
      ogg.tag()->addPicture(pic);
    }
    if (!ogg.save()) {
      result.error = QStringLiteral("Failed to save Ogg metadata to %1").arg(filePath);
      return result;
    }
    result.ok = true;
    return result;
  }

  if (ext == QLatin1String("opus")) {
    TagLib::Ogg::Opus::File opus(encoded.constData());
    if (!opus.isValid() || !opus.tag()) {
      result.error = QStringLiteral("Invalid Opus file: %1").arg(filePath);
      return result;
    }
    writeXiphCommentFields(opus.tag(), metadata, &result.unsupportedFields);
    opus.tag()->removeAllPictures();
    for (const EmbeddedPicture &ep : metadata.pictures) {
      if (ep.data.isEmpty()) {
        continue;
      }
      QString picErr;
      TagLib::FLAC::Picture *pic = toFlacPicture(ep, &picErr);
      if (!pic) {
        result.unsupportedFields.append(QStringLiteral("PICTURE"));
        continue;
      }
      opus.tag()->addPicture(pic);
    }
    if (!opus.save()) {
      result.error = QStringLiteral("Failed to save Opus metadata to %1").arg(filePath);
      return result;
    }
    result.ok = true;
    return result;
  }

  if (ext == QLatin1String("wav")) {
    TagLib::RIFF::WAV::File wav(encoded.constData());
    if (!wav.isValid()) {
      result.error = QStringLiteral("Invalid WAV file: %1").arg(filePath);
      return result;
    }
    const TagLib::PropertyMap rejected = wav.setProperties(toTagLibPropertyMap(metadata));
    collectRejectedProperties(rejected, &result.unsupportedFields);
    if (TagLib::ID3v2::Tag *id3 = wav.ID3v2Tag()) {
      writeId3Pictures(id3, metadata.pictures, &result.unsupportedFields);
    } else if (!metadata.pictures.isEmpty()) {
      result.unsupportedFields.append(QStringLiteral("PICTURE"));
    }
    if (!wav.save()) {
      result.error = QStringLiteral("Failed to save WAV metadata to %1").arg(filePath);
      return result;
    }
    result.ok = true;
    return result;
  }

  TagLib::FileRef ref(encoded.constData());
  if (ref.isNull() || !ref.file()) {
    result.error = QStringLiteral("Unsupported audio format for metadata: %1").arg(filePath);
    return result;
  }
  const TagLib::PropertyMap rejected = ref.file()->setProperties(toTagLibPropertyMap(metadata));
  collectRejectedProperties(rejected, &result.unsupportedFields);
  if (!metadata.pictures.isEmpty()) {
    TagLib::List<TagLib::VariantMap> picMaps;
    for (const EmbeddedPicture &ep : metadata.pictures) {
      if (ep.data.isEmpty()) {
        continue;
      }
      TagLib::VariantMap vm;
      vm.insert("data", toByteVector(ep.data));
      vm.insert("mimeType", toTagLibString(ep.mimeType));
      vm.insert("description", toTagLibString(ep.description));
      vm.insert("pictureType", TagLib::FLAC::Picture::typeToString(
                                   TagLib::FLAC::Picture::typeFromUInt(
                                       static_cast<unsigned int>(std::max(0, ep.type)))));
      picMaps.append(vm);
    }
    if (!ref.file()->setComplexProperties("PICTURE", picMaps)) {
      result.unsupportedFields.append(QStringLiteral("PICTURE"));
    }
  }
  if (!ref.save()) {
    result.error = QStringLiteral("Failed to save metadata to %1").arg(filePath);
    return result;
  }
  result.ok = true;
  return result;
}

bool writePicturesDirect(const QString &filePath, const QList<EmbeddedPicture> &pictures,
                         QString *error) {
  const QByteArray encoded = QFile::encodeName(filePath);
  const QString ext = containerKind(filePath);

  if (ext == QLatin1String("flac")) {
    TagLib::FLAC::File flac(encoded.constData());
    if (!flac.isValid()) {
      if (error) {
        *error = QStringLiteral("Invalid FLAC file: %1").arg(filePath);
      }
      return false;
    }
    flac.removePictures();
    for (const EmbeddedPicture &ep : pictures) {
      if (ep.data.isEmpty()) {
        continue;
      }
      TagLib::FLAC::Picture *pic = toFlacPicture(ep, error);
      if (!pic) {
        return false;
      }
      flac.addPicture(pic);
    }
    if (!flac.save()) {
      if (error) {
        *error = QStringLiteral("Failed to save FLAC pictures to %1").arg(filePath);
      }
      return false;
    }
    return true;
  }

  if (ext == QLatin1String("mp3")) {
    TagLib::MPEG::File mp3(encoded.constData());
    if (!mp3.isValid()) {
      if (error) {
        *error = QStringLiteral("Invalid MP3 file: %1").arg(filePath);
      }
      return false;
    }
    TagLib::ID3v2::Tag *id3 = mp3.ID3v2Tag(!pictures.isEmpty());
    if (!id3) {
      return pictures.isEmpty();
    }
    QStringList unsupported;
    writeId3Pictures(id3, pictures, &unsupported);
    if (!unsupported.isEmpty()) {
      if (error) {
        *error = QStringLiteral("Unsupported picture payload");
      }
      return false;
    }
    if (!mp3.save()) {
      if (error) {
        *error = QStringLiteral("Failed to save MP3 pictures to %1").arg(filePath);
      }
      return false;
    }
    return true;
  }

  if (ext == QLatin1String("m4a") || ext == QLatin1String("mp4") || ext == QLatin1String("aac")) {
    TagLib::MP4::File mp4(encoded.constData());
    if (!mp4.isValid() || !mp4.tag()) {
      if (error) {
        *error = QStringLiteral("Invalid MP4 file: %1").arg(filePath);
      }
      return false;
    }
    QStringList unsupported;
    writeMp4Pictures(mp4.tag(), pictures, &unsupported);
    if (!unsupported.isEmpty()) {
      if (error) {
        *error = QStringLiteral("Unsupported MP4 picture fields: %1")
                     .arg(unsupported.join(QStringLiteral(", ")));
      }
      return false;
    }
    if (!mp4.save()) {
      if (error) {
        *error = QStringLiteral("Failed to save MP4 pictures to %1").arg(filePath);
      }
      return false;
    }
    return true;
  }

  if (ext == QLatin1String("ogg")) {
    TagLib::Ogg::Vorbis::File ogg(encoded.constData());
    if (!ogg.isValid() || !ogg.tag()) {
      return false;
    }
    ogg.tag()->removeAllPictures();
    for (const EmbeddedPicture &ep : pictures) {
      if (ep.data.isEmpty()) {
        continue;
      }
      TagLib::FLAC::Picture *pic = toFlacPicture(ep, error);
      if (!pic) {
        return false;
      }
      ogg.tag()->addPicture(pic);
    }
    return ogg.save();
  }

  if (ext == QLatin1String("opus")) {
    TagLib::Ogg::Opus::File opus(encoded.constData());
    if (!opus.isValid() || !opus.tag()) {
      return false;
    }
    opus.tag()->removeAllPictures();
    for (const EmbeddedPicture &ep : pictures) {
      if (ep.data.isEmpty()) {
        continue;
      }
      TagLib::FLAC::Picture *pic = toFlacPicture(ep, error);
      if (!pic) {
        return false;
      }
      opus.tag()->addPicture(pic);
    }
    return opus.save();
  }

  if (ext == QLatin1String("wav")) {
    TagLib::RIFF::WAV::File wav(encoded.constData());
    if (!wav.isValid()) {
      return false;
    }
    TagLib::ID3v2::Tag *id3 = wav.ID3v2Tag();
    if (!id3) {
      return pictures.isEmpty();
    }
    writeId3Pictures(id3, pictures, nullptr);
    return wav.save();
  }

  if (error) {
    *error = QStringLiteral("Unsupported format for embedded artwork: %1").arg(ext);
  }
  return false;
}

QString sha256Hex(const QByteArray &data) {
  return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

void appendVerificationUnsupported(const AudioMetadataVerification &verification,
                                   QStringList *unsupported) {
  if (!unsupported) {
    return;
  }
  for (const QString &mismatch : verification.mismatches) {
    QString field;
    if (mismatch.startsWith(QStringLiteral("Tag '"))) {
      const qsizetype end = mismatch.indexOf(QLatin1Char('\''), 5);
      if (end > 5) {
        field = mismatch.mid(5, end - 5);
      }
    } else if (mismatch.contains(QStringLiteral("type mismatch"), Qt::CaseInsensitive)) {
      field = QStringLiteral("PICTURE_TYPE");
    } else if (mismatch.contains(QStringLiteral("description mismatch"),
                                 Qt::CaseInsensitive)) {
      field = QStringLiteral("PICTURE_DESCRIPTION");
    } else if (mismatch.contains(QStringLiteral("MIME mismatch"), Qt::CaseInsensitive)) {
      field = QStringLiteral("PICTURE_MIME");
    } else {
      field = QStringLiteral("PICTURE");
    }
    if (!unsupported->contains(field)) {
      unsupported->append(field);
    }
  }
}

} // namespace

void silenceTagLibWarnings() {
  static const bool installed = []() {
    // TagLib owns the process-wide listener slot, so keep this listener alive
    // for the process lifetime. Other libraries' stderr diagnostics remain
    // untouched.
    TagLib::setDebugListener(new DiscardTagLibDebugListener);
    return true;
  }();
  Q_UNUSED(installed);
}

bool read(const QString &filePath, AudioMetadata *out, QString *error) {
  silenceTagLibWarnings();
  if (!out) {
    return false;
  }
  *out = AudioMetadata{};
  if (filePath.trimmed().isEmpty() || !QFileInfo::exists(filePath)) {
    if (error) {
      *error = QStringLiteral("File does not exist: %1").arg(filePath);
    }
    return false;
  }

  const QByteArray encoded = QFile::encodeName(filePath);
  const QString ext = containerKind(filePath);
  out->sourceContainer = ext;

  if (ext == QLatin1String("flac")) {
    TagLib::FLAC::File flac(encoded.constData());
    if (!flac.isValid()) {
      if (error) {
        *error = QStringLiteral("Cannot open FLAC file: %1").arg(filePath);
      }
      return false;
    }
    if (const TagLib::Ogg::XiphComment *xiph = flac.xiphComment(false)) {
      readXiphComment(xiph, out);
    }
    if (out->properties.isEmpty()) {
      readPropertyMap(flac.properties(), out);
    }
    for (const TagLib::FLAC::Picture *pic : flac.pictureList()) {
      EmbeddedPicture ep = fromFlacPicture(pic);
      if (!ep.isEmpty()) {
        out->pictures.append(std::move(ep));
      }
    }
    return true;
  }

  if (ext == QLatin1String("mp3")) {
    TagLib::MPEG::File mp3(encoded.constData());
    if (!mp3.isValid()) {
      if (error) {
        *error = QStringLiteral("Cannot open MP3 file: %1").arg(filePath);
      }
      return false;
    }
    readPropertyMap(mp3.properties(), out);
    out->pictures = readId3Pictures(mp3.ID3v2Tag(false));
    return true;
  }

  if (ext == QLatin1String("m4a") || ext == QLatin1String("mp4") || ext == QLatin1String("aac")) {
    TagLib::MP4::File mp4(encoded.constData());
    if (!mp4.isValid()) {
      if (error) {
        *error = QStringLiteral("Cannot open MP4 file: %1").arg(filePath);
      }
      return false;
    }
    readPropertyMap(mp4.properties(), out);
    if (mp4.tag()) {
      const TagLib::MP4::CoverArtList covers = mp4.tag()->item("covr").toCoverArtList();
      for (const TagLib::MP4::CoverArt &cover : covers) {
        if (cover.data().isEmpty()) {
          continue;
        }
        EmbeddedPicture ep;
        ep.data = fromByteVector(cover.data());
        ep.mimeType = mp4CoverFormatMime(cover.format());
        ep.type = EmbeddedPicture::kTypeFrontCover;
        AudioMetadataUtils::populateImageDimensions(&ep);
        out->pictures.append(std::move(ep));
      }
    }
    return true;
  }

  if (ext == QLatin1String("ogg")) {
    TagLib::Ogg::Vorbis::File ogg(encoded.constData());
    if (!ogg.isValid()) {
      if (error) {
        *error = QStringLiteral("Cannot open Ogg file: %1").arg(filePath);
      }
      return false;
    }
    readXiphComment(ogg.tag(), out);
    if (ogg.tag()) {
      for (const TagLib::FLAC::Picture *pic : ogg.tag()->pictureList()) {
        EmbeddedPicture ep = fromFlacPicture(pic);
        if (!ep.isEmpty()) {
          out->pictures.append(std::move(ep));
        }
      }
    }
    return true;
  }

  if (ext == QLatin1String("opus")) {
    TagLib::Ogg::Opus::File opus(encoded.constData());
    if (!opus.isValid()) {
      if (error) {
        *error = QStringLiteral("Cannot open Opus file: %1").arg(filePath);
      }
      return false;
    }
    readXiphComment(opus.tag(), out);
    if (opus.tag()) {
      for (const TagLib::FLAC::Picture *pic : opus.tag()->pictureList()) {
        EmbeddedPicture ep = fromFlacPicture(pic);
        if (!ep.isEmpty()) {
          out->pictures.append(std::move(ep));
        }
      }
    }
    return true;
  }

  if (ext == QLatin1String("wav")) {
    TagLib::RIFF::WAV::File wav(encoded.constData());
    if (!wav.isValid()) {
      if (error) {
        *error = QStringLiteral("Cannot open WAV file: %1").arg(filePath);
      }
      return false;
    }
    readPropertyMap(wav.properties(), out);
    if (wav.hasID3v2Tag()) {
      out->pictures = readId3Pictures(wav.ID3v2Tag());
    }
    return true;
  }

  TagLib::FileRef ref(encoded.constData());
  if (ref.isNull() || !ref.file()) {
    if (error) {
      *error = QStringLiteral("Cannot open audio file: %1").arg(filePath);
    }
    return false;
  }
  readPropertyMap(ref.file()->properties(), out);
  const TagLib::List<TagLib::VariantMap> picMaps = ref.file()->complexProperties("PICTURE");
  for (const TagLib::VariantMap &vm : picMaps) {
    const auto dataIt = vm.find("data");
    if (dataIt == vm.end()) {
      continue;
    }
    const QByteArray bytes = fromByteVector(dataIt->second.value<TagLib::ByteVector>());
    if (bytes.isEmpty()) {
      continue;
    }
    EmbeddedPicture ep;
    ep.data = bytes;
    if (auto it = vm.find("mimeType"); it != vm.end()) {
      ep.mimeType = fromTagLibString(it->second.value<TagLib::String>());
    }
    if (ep.mimeType.isEmpty()) {
      ep.mimeType = AudioMetadataUtils::detectImageMimeType(bytes);
    }
    if (auto it = vm.find("description"); it != vm.end()) {
      ep.description = fromTagLibString(it->second.value<TagLib::String>());
    }
    if (auto it = vm.find("pictureType"); it != vm.end()) {
      ep.type = TagLib::FLAC::Picture::typeFromString(it->second.value<TagLib::String>());
    }
    AudioMetadataUtils::populateImageDimensions(&ep);
    out->pictures.append(std::move(ep));
  }
  return true;
}

AudioMetadata read(const QString &filePath, bool *ok, QString *error) {
  AudioMetadata meta;
  const bool success = read(filePath, &meta, error);
  if (ok) {
    *ok = success;
  }
  return meta;
}

QList<EmbeddedPicture> readPictures(const QString &filePath, bool *ok, QString *error) {
  const AudioMetadata meta = read(filePath, ok, error);
  return meta.pictures;
}

AudioMetadataWriteResult write(const QString &filePath, const AudioMetadata &metadata, bool atomic,
                               bool preserveMtime) {
  silenceTagLibWarnings();
  if (!atomic) {
    AudioMetadataWriteResult result = writeMetadataDirect(filePath, metadata);
    if (result.ok) {
      appendVerificationUnsupported(verify(filePath, metadata), &result.unsupportedFields);
    }
    return result;
  }

  AudioMetadataWriteResult result;
  QString rewriteError;
  const bool ok = AudioMetadataUtils::atomicRewriteFile(
      filePath,
      [&](const QString &tempPath, QString *err) {
        result = writeMetadataDirect(tempPath, metadata);
        if (result.ok) {
          appendVerificationUnsupported(verify(tempPath, metadata), &result.unsupportedFields);
        }
        if (result.ok && !result.unsupportedFields.isEmpty()) {
          result.error = QStringLiteral("Unsupported metadata fields: %1")
                             .arg(result.unsupportedFields.join(QStringLiteral(", ")));
          result.ok = false;
        }
        if (!result.ok && err) {
          *err = result.error;
        }
        return result.ok;
      },
      preserveMtime, &rewriteError);
  if (!ok) {
    result.ok = false;
    if (result.error.isEmpty()) {
      result.error = rewriteError;
    }
  }
  return result;
}

bool replacePictures(const QString &filePath, const QList<EmbeddedPicture> &pictures,
                     bool preserveMtime, QString *error) {
  silenceTagLibWarnings();
  return AudioMetadataUtils::atomicRewriteFile(
      filePath,
      [&](const QString &tempPath, QString *err) {
        return writePicturesDirect(tempPath, pictures, err);
      },
      preserveMtime, error);
}

bool replaceFrontCover(const QString &filePath, const QByteArray &imageData, const QString &mimeType,
                       const QString &description, bool preserveMtime, QString *error) {
  silenceTagLibWarnings();
  if (imageData.isEmpty()) {
    return removeFrontCover(filePath, preserveMtime, error);
  }
  const QString effectiveMime =
      mimeType.isEmpty() ? AudioMetadataUtils::detectImageMimeType(imageData) : mimeType;
  if (!effectiveMime.startsWith(QLatin1String("image/"))) {
    if (error) {
      *error = QStringLiteral("Invalid image data for front cover");
    }
    return false;
  }

  bool readOk = false;
  AudioMetadata existing = read(filePath, &readOk, error);
  if (!readOk) {
    return false;
  }
  EmbeddedPicture replacement;
  replacement.data = imageData;
  replacement.mimeType = effectiveMime;
  replacement.description = description;
  replacement.type = EmbeddedPicture::kTypeFrontCover;
  AudioMetadataUtils::populateImageDimensions(&replacement);
  existing.replaceFrontCover(replacement);
  return replacePictures(filePath, existing.pictures, preserveMtime, error);
}

bool removeFrontCover(const QString &filePath, bool preserveMtime, QString *error) {
  silenceTagLibWarnings();
  bool readOk = false;
  AudioMetadata existing = read(filePath, &readOk, error);
  if (!readOk) {
    return false;
  }
  existing.removeFrontCover();
  return replacePictures(filePath, existing.pictures, preserveMtime, error);
}

bool removeAllPictures(const QString &filePath, bool preserveMtime, QString *error) {
  silenceTagLibWarnings();
  return replacePictures(filePath, {}, preserveMtime, error);
}

AudioMetadataVerification verify(const QString &filePath, const AudioMetadata &expected,
                                   const QStringList &ignoredUnsupportedFields) {
  AudioMetadataVerification verification;
  bool readOk = false;
  QString readError;
  const AudioMetadata actual = read(filePath, &readOk, &readError);
  if (!readOk) {
    verification.mismatches.append(
        readError.isEmpty() ? QStringLiteral("Cannot read metadata for verification") : readError);
    return verification;
  }

  const QString destContainer = containerKind(filePath);
  auto isIgnored = [&ignoredUnsupportedFields](const QString &key) {
    for (const QString &ignored : ignoredUnsupportedFields) {
      if (ignored.compare(key, Qt::CaseInsensitive) == 0) {
        return true;
      }
    }
    return false;
  };

  for (auto it = expected.properties.constBegin(); it != expected.properties.constEnd(); ++it) {
    const QString key = it.key().trimmed().toUpper();
    QStringList expectedVals;
    for (const QString &v : it.value()) {
      expectedVals.append(v);
    }
    if (expectedVals.isEmpty()) {
      continue;
    }
    const QStringList actualVals = actual.values(key);
    if (actualVals != expectedVals) {
      const QString detail = QStringLiteral("Tag '%1' mismatch (expected [%2], got [%3])")
                                 .arg(key, expectedVals.join(QStringLiteral(", ")),
                                      actualVals.join(QStringLiteral(", ")));
      if (isIgnored(key)) {
        verification.warnings.append(detail);
      } else {
        verification.mismatches.append(detail);
      }
    }
  }

  QList<EmbeddedPicture> expectedPics;
  for (const EmbeddedPicture &p : expected.pictures) {
    if (!p.isEmpty()) {
      expectedPics.append(p);
    }
  }
  if (actual.pictures.size() != expectedPics.size()) {
    const QString detail = QStringLiteral("Picture count mismatch (expected %1, got %2)")
                               .arg(expectedPics.size())
                               .arg(actual.pictures.size());
    if (isIgnored(QStringLiteral("PICTURE")) || isIgnored(QStringLiteral("PICTURE_FORMAT"))) {
      verification.warnings.append(detail);
    } else {
      verification.mismatches.append(detail);
    }
  } else {
    for (int i = 0; i < expectedPics.size(); ++i) {
      const EmbeddedPicture &exp = expectedPics.at(i);
      const EmbeddedPicture &act = actual.pictures.at(i);
      if (sha256Hex(exp.data) != sha256Hex(act.data)) {
        verification.mismatches.append(
            QStringLiteral("Picture #%1 binary payload mismatch").arg(i));
      }
      if (!exp.mimeType.isEmpty() && exp.mimeType != act.mimeType) {
        verification.mismatches.append(
            QStringLiteral("Picture #%1 MIME mismatch (expected %2, got %3)")
                .arg(i)
                .arg(exp.mimeType, act.mimeType));
      }
      if (exp.type != act.type) {
        const QString detail =
            QStringLiteral("Picture #%1 type mismatch (expected %2, got %3)")
                .arg(i)
                .arg(exp.type)
                .arg(act.type);
        if (isIgnored(QStringLiteral("PICTURE_TYPE"))) {
          verification.warnings.append(detail);
        } else {
          verification.mismatches.append(detail);
        }
      }
      if (exp.description != act.description) {
        const QString detail =
            QStringLiteral("Picture #%1 description mismatch").arg(i);
        if (isIgnored(QStringLiteral("PICTURE_DESCRIPTION"))) {
          verification.warnings.append(detail);
        } else {
          verification.mismatches.append(detail);
        }
      }
      if (destContainer == QLatin1String("flac") || destContainer == QLatin1String("ogg") ||
          destContainer == QLatin1String("opus")) {
        if ((exp.width > 0 && exp.width != act.width) ||
            (exp.height > 0 && exp.height != act.height) ||
            (exp.colorDepth > 0 && exp.colorDepth != act.colorDepth) ||
            (exp.indexedColors > 0 && exp.indexedColors != act.indexedColors)) {
          verification.mismatches.append(
              QStringLiteral("Picture #%1 dimension/depth attributes mismatch").arg(i));
        }
      }
    }
  }

  verification.ok = verification.mismatches.isEmpty();
  return verification;
}

AudioMetadataWriteVerification writeStrippedAndVerify(const QString &filePath,
                                                     AudioMetadata metadata) {
  AudioMetadataWriteVerification result;
  metadata.stripInvalidatedAudioTags();
  if (metadata.isEmpty()) {
    result.write.ok = true;
    result.verification.ok = true;
    return result;
  }

  result.write = write(filePath, metadata, /*atomic=*/false, /*preserveMtime=*/false);
  if (!result.write.ok) {
    return result;
  }
  result.verification = verify(filePath, metadata, result.write.unsupportedFields);
  return result;
}

bool readAudioDurationMs(const QString &filePath, qint64 *durationMs) {
  silenceTagLibWarnings();
  if (!durationMs || filePath.trimmed().isEmpty() || !QFileInfo::exists(filePath)) {
    return false;
  }
  const QByteArray encoded = QFile::encodeName(filePath);
  TagLib::FileRef ref(encoded.constData());
  if (ref.isNull() || !ref.audioProperties()) {
    return false;
  }
  qint64 ms = static_cast<qint64>(ref.audioProperties()->lengthInMilliseconds());
  if (ms <= 0) {
    ms = static_cast<qint64>(ref.audioProperties()->lengthInSeconds()) * 1000;
  }
  *durationMs = ms;
  return true;
}

} // namespace CommonUi::AudioMetadataIo
