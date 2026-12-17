#include "project.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QSize>
#include <cmath>
#include <QSaveFile>
#include <QSet>
#include <algorithm>
#include <numeric>
#include <clocale>

namespace {

const char *kName = "shotcut:name";
const char *kAudio = "shotcut:audio";
const char *kVideo = "shotcut:video";
const char *kCaption = "shotcut:caption";
const int kUndoLimit = 100;

// The xml producer hands back the root service dressed as an "xml" producer.
// When that root is a tractor, its identity has to be restored, or saving
// would write a reference to the file it came from instead of its contents.
std::unique_ptr<Mlt::Tractor> unwrapTractor(Mlt::Producer &root) {
    if (root.get_int("_original_type") != mlt_service_tractor_type && root.type() != mlt_service_tractor_type)
        return nullptr;
    auto tractor = std::make_unique<Mlt::Tractor>(static_cast<mlt_tractor>(root.get_producer()->child));
    if (!tractor->is_valid())
        return nullptr;
    tractor->set("mlt_type", "tractor");
    tractor->set("mlt_service", "tractor");
    tractor->set("resource", "<tractor>");
    // Services kept outside the timeline, like Shotcut's playlist bin
    // (main_bin), load into an "xml_retain" list but are only written back
    // when registered as "xml_retain <id>", which is what Shotcut does too.
    if (auto *retained = static_cast<mlt_properties>(root.get_data("xml_retain"))) {
        for (int i = 0; i < mlt_properties_count(retained); ++i) {
            const QByteArray name = QByteArray("xml_retain ") + mlt_properties_get_name(retained, i);
            tractor->set(name.constData(), mlt_properties_get_data_at(retained, i, nullptr), 0);
        }
    }
    return tractor;
}

QString captionFor(Mlt::Producer &producer) {
    Mlt::Producer parent = producer.parent();
    for (Mlt::Producer *p : {&producer, &parent}) {
        if (p->get(kCaption) && *p->get(kCaption))
            return QString::fromUtf8(p->get(kCaption));
    }
    const QString resource = QString::fromUtf8(parent.get("resource"));
    const QString service = QString::fromUtf8(parent.get("mlt_service"));
    if (service == "color")
        return QObject::tr("Color");
    if (resource.isEmpty() || resource.startsWith('<'))
        return service;
    return QFileInfo(resource).fileName();
}

}  // namespace

// ---- Clip properties -------------------------------------------------------

namespace {

const char *kFilter = "shotcut:filter";
const char *kAnimIn = "shotcut:animIn";
const char *kAnimOut = "shotcut:animOut";

struct FadeSpec {
    const char *name;
    const char *service;
    bool in;
    bool audio;
};

const FadeSpec *fadeSpec(const QString &kind) {
    static const FadeSpec specs[] = {{"fadeInBrightness", "brightness", true, false},
                                     {"fadeOutBrightness", "brightness", false, false},
                                     {"fadeInVolume", "volume", true, true},
                                     {"fadeOutVolume", "volume", false, true}};
    if (kind == "videoIn")
        return &specs[0];
    if (kind == "videoOut")
        return &specs[1];
    if (kind == "audioIn")
        return &specs[2];
    if (kind == "audioOut")
        return &specs[3];
    return nullptr;
}

// The file behind a clip, looking through a timewarp to the real media.
QString mediaResource(Mlt::Producer &parent) {
    if (qstrcmp(parent.get("mlt_service"), "timewarp") == 0 && parent.get("warp_resource"))
        return QString::fromUtf8(parent.get("warp_resource"));
    return QString::fromUtf8(parent.get("resource"));
}

// The picture's size as decoded, turned for phone rotation metadata.
QSize mediaSize(Mlt::Producer &parent) {
    const QByteArray stream = "meta.media." + QByteArray::number(parent.get_int("video_index")) + ".codec.";
    int w = parent.get_int("meta.media.width"), h = parent.get_int("meta.media.height");
    if (w <= 0 || h <= 0) {
        w = parent.get_int((stream + "width").constData());
        h = parent.get_int((stream + "height").constData());
    }
    const int rotate = qAbs(parent.get_int((stream + "rotate").constData())) % 180;
    return rotate == 90 ? QSize(h, w) : QSize(w, h);
}

double clipSpeed(Mlt::Producer &parent) {
    if (qstrcmp(parent.get("mlt_service"), "timewarp") == 0)
        return parent.get_double("warp_speed") != 0 ? parent.get_double("warp_speed") : 1.0;
    return 1.0;
}

}  // namespace


namespace Timeline {

void splitAt(Mlt::Playlist &playlist, int position) {
    if (position <= 0 || position >= playlist.get_playtime())
        return;
    const int index = playlist.get_clip_index_at(position);
    if (index >= 0 && index < playlist.count() && playlist.clip_start(index) != position)
        playlist.split_at(position);
}

void resizeBlank(Mlt::Playlist &playlist, int index, int delta) {
    const int length = playlist.clip_length(index) + delta;
    if (length <= 0)
        playlist.remove(index);
    else
        playlist.resize_clip(index, 0, length - 1);
}

void overwrite(Mlt::Playlist &playlist, int position, Mlt::Producer &producer) {
    const int length = producer.get_playtime();
    const int total = playlist.get_playtime();
    if (position >= total) {
        if (position > total)
            playlist.blank(position - total - 1);
        playlist.append(producer, producer.get_in(), producer.get_out());
        return;
    }
    splitAt(playlist, position);
    splitAt(playlist, position + length);
    // Count first: removing a clip pulls the later ones forward.
    const int index = playlist.get_clip_index_at(position);
    int covered = 0;
    while (index + covered < playlist.count() && playlist.clip_start(index + covered) < position + length)
        ++covered;
    while (covered-- > 0)
        playlist.remove(index);
    playlist.insert(producer, index, producer.get_in(), producer.get_out());
    playlist.consolidate_blanks(0);
}

}  // namespace Timeline

void Project::initializeMlt() {
    static bool done = false;
    if (done)
        return;
    done = true;
    // MLT reads numbers in properties with the C locale's decimal point; a
    // language with decimal commas would otherwise read 0.5 as 0.
    std::setlocale(LC_NUMERIC, "C");
    // MLT's audio output starts SDL, which otherwise takes over SIGTERM and
    // SIGINT and then never acts on them, so the app (like Shotcut) could not
    // be closed by the session or by kill.
    if (!qEnvironmentVariableIsSet("SDL_NO_SIGNAL_HANDLERS"))
        qputenv("SDL_NO_SIGNAL_HANDLERS", "1");
    mlt_log_set_level(qEnvironmentVariableIsSet("OMARCHY_CUT_DEBUG") ? MLT_LOG_VERBOSE : MLT_LOG_QUIET);
    Mlt::Factory::init();
}

Project::Project(QObject *parent) : QObject(parent) {
    initializeMlt();
    m_profile = std::make_unique<Mlt::Profile>();
    m_profile->set_explicit(0);
}

Project::~Project() {
    m_tractor.reset();
    m_root.reset();
}

QString Project::title() const {
    if (!m_path.isEmpty())
        return QFileInfo(m_path).completeBaseName();
    return m_tractor ? tr("Untitled") : QString();
}

int Project::length() const { return m_tractor ? m_tractor->get_playtime() : 0; }
double Project::fps() const { return m_profile->fps() > 0 ? m_profile->fps() : 30.0; }
int Project::width() const { return m_profile->width(); }
int Project::height() const { return m_profile->height(); }
double Project::displayAspect() const {
    const double dar = m_profile->dar();
    return dar > 0 ? dar : 16.0 / 9.0;
}

bool Project::fail(const QString &message) {
    m_error = message;
    emit errorOccurred(message);
    return false;
}

std::unique_ptr<Mlt::Playlist> Project::playlist(int track) const {
    if (!m_tractor || track < 0 || track >= m_tractor->count())
        return nullptr;
    std::unique_ptr<Mlt::Producer> producer(m_tractor->track(track));
    if (!producer || !producer->is_valid() || producer->type() != mlt_service_playlist_type)
        return nullptr;
    return std::make_unique<Mlt::Playlist>(*producer);
}

bool Project::isBackground(int track) const {
    auto list = playlist(track);
    return list && qstrcmp(list->get("id"), "background") == 0;
}

bool Project::isAudioTrack(int track) const {
    auto list = playlist(track);
    return list && (list->get_int(kAudio) || (!list->get_int(kVideo) && list->get_int("hide") == 1));
}

QVariantList Project::tracks() const {
    QVariantList video, audio;
    if (!m_tractor)
        return {};
    for (int t = 0; t < m_tractor->count(); ++t) {
        auto list = playlist(t);
        if (!list || isBackground(t))
            continue;
        const bool isAudio = isAudioTrack(t);
        const int hide = list->get_int("hide");
        QVariantList clips;
        for (int c = 0; c < list->count(); ++c) {
            if (list->is_blank(c))
                continue;
            std::unique_ptr<Mlt::Producer> clip(list->get_clip(c));
            if (!clip)
                continue;
            Mlt::Producer parent = clip->parent();
            clips.append(QVariantMap{{"index", c},
                                     {"start", list->clip_start(c)},
                                     {"length", list->clip_length(c)},
                                     {"in", clip->get_in()},
                                     {"out", clip->get_out()},
                                     {"mediaLength", parent.get_length()},
                                     {"name", captionFor(*clip)},
                                     {"filters", clip->filter_count()},
                                     {"resource", mediaResource(parent)},
                                     {"speed", clipSpeed(parent)},
                                     {"hasAudio", parent.get("audio_index") && parent.get_int("audio_index") >= 0},
                                     {"fadeIn", qMax(fadeFrames(*clip, "fadeInBrightness", true), fadeFrames(*clip, "fadeInVolume", true))},
                                     {"fadeOut", qMax(fadeFrames(*clip, "fadeOutBrightness", false), fadeFrames(*clip, "fadeOutVolume", false))}});
        }
        QString name = QString::fromUtf8(list->get(kName));
        if (name.isEmpty())
            name = (isAudio ? "A" : "V") + QString::number(t);
        const QVariantMap entry{{"index", t},
                                {"name", name},
                                {"audio", isAudio},
                                {"hidden", !isAudio && (hide & 1)},
                                {"muted", bool(hide & 2)},
                                {"clips", clips}};
        (isAudio ? audio : video).append(entry);
    }
    // Shotcut shows video tracks top-down from the highest, then audio.
    std::reverse(video.begin(), video.end());
    return video + audio;
}

QVariantList Project::editPoints() const {
    QSet<int> points{0};
    if (m_tractor) {
        for (int t = 0; t < m_tractor->count(); ++t) {
            auto list = playlist(t);
            if (!list || isBackground(t))
                continue;
            for (int c = 0; c < list->count(); ++c) {
                if (list->is_blank(c))
                    continue;
                points.insert(list->clip_start(c));
                points.insert(list->clip_start(c) + list->clip_length(c));
            }
        }
    }
    QList<int> sorted(points.begin(), points.end());
    std::sort(sorted.begin(), sorted.end());
    QVariantList result;
    for (int p : sorted)
        result.append(p);
    return result;
}

QStringList Project::mediaPaths() const {
    QStringList paths;
    if (!m_tractor)
        return paths;
    for (int t = 0; t < m_tractor->count(); ++t) {
        auto list = playlist(t);
        if (!list)
            continue;
        for (int c = 0; c < list->count(); ++c) {
            if (list->is_blank(c))
                continue;
            std::unique_ptr<Mlt::Producer> clip(list->get_clip(c));
            const QString resource = QString::fromUtf8(clip->parent().get("resource"));
            if (QFileInfo(resource).isAbsolute())
                paths << QFileInfo(resource).absoluteFilePath();
        }
    }
    paths.removeDuplicates();
    return paths;
}

int Project::clipAt(int track, int position) const {
    auto list = playlist(track);
    if (!list || position < 0 || position >= list->get_playtime())
        return -1;
    const int index = list->get_clip_index_at(position);
    return index >= 0 && index < list->count() && !list->is_blank(index) ? index : -1;
}

QString Project::timecode(int frames) const {
    const int rate = qMax(1, qRound(fps()));
    frames = qMax(0, frames);
    const int f = frames % rate, s = frames / rate % 60, m = frames / rate / 60 % 60, h = frames / rate / 3600;
    auto two = [](int v) { return QString::number(v).rightJustified(2, '0'); };
    return (h ? QString::number(h) + ":" : QString()) + two(m) + ":" + two(s) + ":" + two(f);
}

QString Project::root() const {
    if (!m_path.isEmpty())
        return QFileInfo(m_path).absolutePath();
    return m_root_directory.isEmpty() ? QDir::homePath() : m_root_directory;
}

QString Project::toXml(const QString &rootDirectory) const {
    if (!m_tractor)
        return {};
    Mlt::Consumer consumer(*m_profile, "xml", "string");
    consumer.set("store", "shotcut");
    consumer.set("root", (rootDirectory.isEmpty() ? root() : rootDirectory).toUtf8().constData());
    consumer.set("title", "omarchy-cut");
    consumer.connect(*m_tractor);
    consumer.run();
    return QString::fromUtf8(consumer.get("string"));
}

void Project::setTractor(std::unique_ptr<Mlt::Producer> root, std::unique_ptr<Mlt::Tractor> tractor) {
    emit aboutToReplaceTractor();
    m_tractor = std::move(tractor);
    m_root = std::move(root);
    emit profileChanged();
    emit tractorReplaced();
    emit timelineChanged();
}

// Puts any MLT root on a timeline: a tractor is the timeline, and anything
// else (a single producer or playlist) becomes the one clip on V1, as Shotcut
// does when a plain MLT file is added to an empty project.
bool Project::adoptRoot(std::unique_ptr<Mlt::Producer> root) {
    if (auto tractor = unwrapTractor(*root)) {
        if (!tractor->get("shotcut"))
            tractor->set("shotcut", 1);
        setTractor(std::move(root), std::move(tractor));
        return true;
    }
    m_tractor.reset();
    newTimeline();
    auto list = playlist(addTrackNow(false));
    list->append(*root);
    adjustBackground();
    emit tractorReplaced();
    emit timelineChanged();
    return true;
}

bool Project::loadXml(const QString &xml, const QString &rootDirectory) {
    // A snapshot carries its own <profile>, so restoring undo/redo also restores
    // any canvas resolution change made since the snapshot was taken.
    const QByteArray data = xml.toUtf8();
    auto nextProfile = std::make_unique<Mlt::Profile>();
    nextProfile->set_explicit(0);
    auto root = std::make_unique<Mlt::Producer>(*nextProfile, "xml-string", data.constData());
    if (!root->is_valid())
        return fail(tr("The project could not be read."));
    nextProfile->set_explicit(1);
    emit aboutToReplaceTractor();
    m_tractor.reset();
    m_root.reset();
    m_profile = std::move(nextProfile);
    m_root_directory = rootDirectory;
    return adoptRoot(std::move(root));
}

bool Project::setResolution(int width, int height) {
    if (!m_tractor)
        return false;
    if (width < 16 || height < 16 || width > 16384 || height > 16384)
        return fail(tr("Resolution must be between 16 and 16384 pixels."));
    const int w = width & ~1;
    const int h = height & ~1;
    if (w == m_profile->width() && h == m_profile->height())
        return true;

    const QString before = toXml();
    auto nextProfile = std::make_unique<Mlt::Profile>();
    const int g = std::gcd(w, h);
    nextProfile->set_width(w);
    nextProfile->set_height(h);
    nextProfile->set_sample_aspect(1, 1);
    nextProfile->set_display_aspect(w / g, h / g);
    nextProfile->set_frame_rate(m_profile->frame_rate_num(), m_profile->frame_rate_den());
    nextProfile->set_progressive(m_profile->progressive());
    nextProfile->set_colorspace(m_profile->colorspace());
    nextProfile->set_explicit(1);

    Mlt::Consumer consumer(*nextProfile, "xml", "string");
    consumer.set("store", "shotcut");
    consumer.set("root", root().toUtf8().constData());
    consumer.set("title", "omarchy-cut");
    consumer.connect(*m_tractor);
    consumer.run();
    const QByteArray data = QByteArray(consumer.get("string"));
    auto root = std::make_unique<Mlt::Producer>(*nextProfile, "xml-string", data.constData());
    if (!root->is_valid())
        return fail(tr("The project could not be resized."));

    m_undo.append(before);
    if (m_undo.size() > kUndoLimit)
        m_undo.removeFirst();
    m_redo.clear();
    emit aboutToReplaceTractor();
    m_tractor.reset();
    m_root.reset();
    m_profile = std::move(nextProfile);
    if (!adoptRoot(std::move(root)))
        return false;
    setDirty(true);
    emit historyChanged();
    return true;
}

bool Project::open(const QString &path) {
    const QFileInfo info(path);
    if (!info.exists())
        return fail(tr("%1 does not exist.").arg(path));
    if (!info.isReadable())
        return fail(tr("%1 cannot be read.").arg(path));

    if (info.suffix().compare("mlt", Qt::CaseInsensitive) != 0) {
        close();
        return addMedia(path);
    }

    emit aboutToReplaceTractor();
    m_tractor.reset();
    m_root.reset();
    // A fresh, non-explicit profile takes the one the file describes.
    m_profile = std::make_unique<Mlt::Profile>();
    m_profile->set_explicit(0);
    const QByteArray file = info.absoluteFilePath().toUtf8();
    auto root = std::make_unique<Mlt::Producer>(*m_profile, "xml", file.constData());
    if (!root->is_valid()) {
        emit tractorReplaced();
        emit timelineChanged();
        return fail(tr("%1 is not an MLT project MLT can read.").arg(info.fileName()));
    }
    m_profile->set_explicit(1);
    m_undo.clear();
    m_redo.clear();
    emit historyChanged();
    setPath(info.absoluteFilePath());
    m_root_directory = info.absolutePath();
    adoptRoot(std::move(root));
    setDirty(false);
    return true;
}

void Project::close() {
    if (!m_tractor && m_path.isEmpty())
        return;
    emit aboutToReplaceTractor();
    m_tractor.reset();
    m_root.reset();
    m_profile = std::make_unique<Mlt::Profile>();
    m_profile->set_explicit(0);
    m_undo.clear();
    m_redo.clear();
    setPath({});
    setDirty(false);
    emit historyChanged();
    emit profileChanged();
    emit tractorReplaced();
    emit timelineChanged();
}

std::unique_ptr<Mlt::Producer> Project::createMedia(const QString &path) {
    const QByteArray file = QFileInfo(path).absoluteFilePath().toUtf8();
    auto producer = std::make_unique<Mlt::Producer>(*m_profile, file.constData());
    if (!producer->is_valid())
        return nullptr;
    const QString service = QString::fromUtf8(producer->get("mlt_service"));
    // Stills have no length of their own; give them Shotcut's default.
    if (service.contains("image") || service.contains("pixbuf") || service.contains("svg")) {
        const int frames = qRound(fps() * 4);
        producer->set("length", frames);
        producer->set_in_and_out(0, frames - 1);
    }
    producer->set(kCaption, QFileInfo(path).fileName().toUtf8().constData());
    return producer;
}

void Project::newTimeline() {
    auto tractor = std::make_unique<Mlt::Tractor>(*m_profile);
    tractor->set("shotcut", 1);
    Mlt::Playlist background(*m_profile);
    background.set("id", "background");
    tractor->set_track(background, 0);
    m_tractor = std::move(tractor);
    m_root.reset();
}

int Project::addTrackNow(bool audio) {
    int number = 1;
    for (int t = 0; t < m_tractor->count(); ++t)
        if (!isBackground(t) && isAudioTrack(t) == audio)
            ++number;
    Mlt::Playlist list(*m_profile);
    list.set(kName, ((audio ? "A" : "V") + QString::number(number)).toUtf8().constData());
    if (audio) {
        list.set(kAudio, 1);
        list.set("hide", 1);
    } else {
        list.set(kVideo, 1);
    }
    const int index = m_tractor->count();
    m_tractor->set_track(list, index);
    plantTransitions(index, audio);
    return index;
}

void Project::plantTransitions(int track, bool audio) {
    std::unique_ptr<Mlt::Field> field(m_tractor->field());
    Mlt::Transition mix(*m_profile, "mix");
    mix.set("always_active", 1);
    mix.set("sum", 1);
    field->plant_transition(mix, 0, track);
    if (audio)
        return;
    Mlt::Transition blend(*m_profile, "qtblend");
    if (!blend.is_valid())
        return;
    blend.set("compositing", 0);
    blend.set("distort", 0);
    field->plant_transition(blend, 0, track);
}

// Shotcut keeps a black clip under everything as long as the timeline, so
// gaps show black and silence instead of nothing.
void Project::adjustBackground() {
    if (!m_tractor || !isBackground(0))
        return;
    auto background = playlist(0);
    int longest = 0;
    for (int t = 1; t < m_tractor->count(); ++t)
        if (auto list = playlist(t))
            longest = qMax(longest, list->get_playtime());
    if (longest == background->get_playtime())
        return;
    if (longest == 0) {
        background->clear();
        return;
    }
    if (background->count() == 0 || background->is_blank(0)) {
        background->clear();
        Mlt::Producer black(*m_profile, "color", "0");
        black.set("mlt_image_format", "rgba");
        black.set("set.test_audio", 0);
        black.set("length", longest);
        black.set("eof", "pause");
        background->append(black, 0, longest - 1);
    } else {
        std::unique_ptr<Mlt::Producer> clip(background->get_clip(0));
        Mlt::Producer parent = clip->parent();
        if (parent.get_length() < longest)
            parent.set("length", longest);
        background->resize_clip(0, 0, longest - 1);
    }
}

bool Project::addMedia(const QString &path, int track) {
    if (!QFileInfo::exists(path))
        return fail(tr("%1 does not exist.").arg(path));
    if (!m_tractor) {
        // A new project takes its size and frame rate from its first video.
        m_profile = std::make_unique<Mlt::Profile>();
        m_profile->set_explicit(0);
        auto probe = createMedia(path);
        if (!probe)
            return fail(tr("%1 is not media MLT can play.").arg(QFileInfo(path).fileName()));
        const QString service = QString::fromUtf8(probe->get("mlt_service"));
        const int videoIndex = probe->get_int("video_index");
        const QByteArray codec = QByteArray("meta.media.") + QByteArray::number(videoIndex) + ".codec.name";
        const QByteArray rate = QByteArray("meta.media.") + QByteArray::number(videoIndex) + ".stream.frame_rate";
        // Album art shows up as an MJPEG or PNG "video" at an absurd rate.
        const bool coverArt = QByteArray(probe->get(codec.constData())).contains("jpeg")
                              || QByteArray(probe->get(codec.constData())) == "png"
                              || probe->get_double(rate.constData()) > 1000;
        if (service.startsWith("avformat") && videoIndex >= 0 && !coverArt) {
            m_profile->from_producer(*probe);
        } else if (!service.startsWith("avformat")) {
            // A still reports its size only once a frame is decoded, and
            // from_producer ignores it, so shape the profile to it directly.
            std::unique_ptr<Mlt::Frame> frame(probe->get_frame());
            mlt_image_format format = mlt_image_rgba;
            int w = 0, h = 0;
            if (frame)
                frame->get_image(format, w, h);
            w = probe->get_int("meta.media.width") & ~1;
            h = probe->get_int("meta.media.height") & ~1;
            if (w > 0 && h > 0) {
                m_profile->set_width(w);
                m_profile->set_height(h);
                m_profile->set_sample_aspect(1, 1);
                m_profile->set_display_aspect(w, h);
                m_profile->set_progressive(1);
                m_profile->set_colorspace(709);
                m_profile->set_frame_rate(30, 1);
            } else {
                m_profile = std::make_unique<Mlt::Profile>("atsc_1080p_30");
            }
        } else {
            // Sound alone: an ordinary HD timeline to put pictures on later.
            m_profile = std::make_unique<Mlt::Profile>("atsc_1080p_30");
        }
        m_profile->set_explicit(1);
        probe.reset();
        m_root_directory = QFileInfo(path).absolutePath();
        emit aboutToReplaceTractor();
        newTimeline();
        addTrackNow(false);
        emit profileChanged();
        emit tractorReplaced();
    }
    auto producer = createMedia(path);
    if (!producer)
        return fail(tr("%1 is not media MLT can play.").arg(QFileInfo(path).fileName()));
    const bool audioOnly = isAudioOnly(*producer);
    return edit([&] {
        int target = track;
        if (!playlist(target) || isBackground(target)) {
            target = -1;
            for (int t = 0; t < m_tractor->count() && target < 0; ++t)
                if (!isBackground(t) && isAudioTrack(t) == audioOnly)
                    target = t;
            if (target < 0) {
                target = addTrackNow(audioOnly);
                normalizeVideoBlends();
            }
        }
        auto list = playlist(target);
        list->append(*producer, producer->get_in(), producer->get_out());
        return true;
    });
}

// Files with sound and no picture (or only album art) go on audio tracks.
bool Project::isAudioOnly(Mlt::Producer &producer) {
    if (!QString::fromUtf8(producer.get("mlt_service")).startsWith("avformat"))
        return false;
    const int videoIndex = producer.get_int("video_index");
    const QByteArray prefix = QByteArray("meta.media.") + QByteArray::number(videoIndex);
    const QByteArray codec = producer.get((prefix + ".codec.name").constData());
    return producer.get_int("audio_index") >= 0
           && (videoIndex < 0 || codec.contains("jpeg") || codec == "png"
               || producer.get_double((prefix + ".stream.frame_rate").constData()) > 1000);
}

bool Project::addMediaAt(const QString &path, int track, int position) {
    if (!m_tractor)
        return addMedia(path);
    if (!playlist(track) || isBackground(track))
        return addMediaOnNewTrack(path, position) >= 0;
    auto producer = createMedia(path);
    if (!producer)
        return fail(tr("%1 is not media MLT can play.").arg(QFileInfo(path).fileName()));
    return edit([&] {
        auto list = playlist(track);
        Timeline::overwrite(*list, qMax(0, position), *producer);
        return true;
    });
}

int Project::addMediaOnNewTrack(const QString &path, int position) {
    if (!m_tractor)
        return addMedia(path) ? tracksOfKind(false).value(0, -1) : -1;
    auto producer = createMedia(path);
    if (!producer) {
        fail(tr("%1 is not media MLT can play.").arg(QFileInfo(path).fileName()));
        return -1;
    }
    int track = -1;
    edit([&] {
        track = addTrackNow(isAudioOnly(*producer));
        normalizeVideoBlends();
        auto list = playlist(track);
        Timeline::overwrite(*list, qMax(0, position), *producer);
        return true;
    });
    return track;
}

bool Project::edit(const std::function<bool()> &operation) {
    if (!m_tractor)
        return false;
    const QString before = toXml();
    // The consumer thread takes the tractor's lock for every frame it pulls.
    m_tractor->lock();
    const bool changed = operation();
    m_tractor->unlock();
    if (!changed)
        return false;
    adjustBackground();
    m_undo.append(before);
    if (m_undo.size() > kUndoLimit)
        m_undo.removeFirst();
    m_redo.clear();
    setDirty(true);
    emit historyChanged();
    emit timelineChanged();
    return true;
}

void Project::copyFilters(Mlt::Producer &from, Mlt::Producer &to) {
    for (int i = 0; i < from.filter_count(); ++i) {
        std::unique_ptr<Mlt::Filter> filter(from.filter(i));
        // Normalizers the loader attached belong to the media, not the clip.
        if (!filter || filter->get_int("_loader"))
            continue;
        Mlt::Filter copy(*m_profile, filter->get("mlt_service"));
        if (!copy.is_valid())
            continue;
        copy.inherit(*filter);
        to.attach(copy);
    }
}

bool Project::split(int track, int position) {
    auto list = playlist(track);
    const int clip = clipAt(track, position);
    if (!list || clip < 0 || list->clip_start(clip) == position)
        return false;
    return edit([&] {
        splitClip(*list, clip, position);
        return true;
    });
}

bool Project::splitAll(int position) {
    if (!m_tractor)
        return false;
    QList<int> targets;
    for (int t = 0; t < m_tractor->count(); ++t) {
        const int clip = clipAt(t, position);
        if (!isBackground(t) && clip >= 0 && playlist(t)->clip_start(clip) != position)
            targets << t;
    }
    if (targets.isEmpty())
        return false;
    return edit([&] {
        for (int t : targets) {
            auto list = playlist(t);
            splitClip(*list, clipAt(t, position), position);
        }
        return true;
    });
}

bool Project::lift(int track, int clip) {
    auto list = playlist(track);
    if (!list || clip < 0 || clip >= list->count() || list->is_blank(clip) || isBackground(track))
        return false;
    return edit([&] {
        const int length = list->clip_length(clip);
        list->remove(clip);
        if (clip < list->count())
            list->insert_blank(clip, length - 1);
        list->consolidate_blanks(0);
        return true;
    });
}

bool Project::rippleDelete(int track, int clip) {
    auto list = playlist(track);
    if (!list || clip < 0 || clip >= list->count() || list->is_blank(clip) || isBackground(track))
        return false;
    return edit([&] {
        list->remove(clip);
        list->consolidate_blanks(0);
        return true;
    });
}

bool Project::moveClip(int track, int clip, int toTrack, int toPosition) {
    auto from = playlist(track), to = playlist(toTrack);
    if (!from || !to || clip < 0 || clip >= from->count() || from->is_blank(clip) || isBackground(toTrack)
        || isBackground(track))
        return false;
    toPosition = qMax(0, toPosition);
    if (track == toTrack && from->clip_start(clip) == toPosition)
        return false;
    return edit([&] {
        // Moving the cut itself keeps its filters and properties with it.
        std::unique_ptr<Mlt::Producer> cut(from->get_clip(clip));
        Mlt::Producer moving(*cut);
        const int length = from->clip_length(clip);
        from->remove(clip);
        if (clip < from->count())
            from->insert_blank(clip, length - 1);
        from->consolidate_blanks(0);
        Timeline::overwrite(*to, toPosition, moving);
        return true;
    });
}

bool Project::trimIn(int track, int clip, int delta) {
    auto list = playlist(track);
    if (!list || clip < 0 || clip >= list->count() || list->is_blank(clip) || delta == 0)
        return false;
    std::unique_ptr<Mlt::Producer> cut(list->get_clip(clip));
    const int in = cut->get_in(), out = cut->get_out();
    // Growing to the left takes from the blank before, and never past the
    // media's first frame; shrinking leaves blank behind so nothing shifts.
    const int room = clip > 0 && list->is_blank(clip - 1) ? list->clip_length(clip - 1) : 0;
    delta = qBound(-qMin(in, room), delta, out - in);
    if (delta == 0)
        return false;
    return edit([&] {
        list->resize_clip(clip, in + delta, out);
        {
            std::unique_ptr<Mlt::Producer> trimmed(list->get_clip(clip));
            retimeFilters(*trimmed);
        }
        if (delta < 0) {
            Timeline::resizeBlank(*list, clip - 1, delta);
        } else {
            list->insert_blank(clip, delta - 1);
            list->consolidate_blanks(0);
        }
        return true;
    });
}

bool Project::trimOut(int track, int clip, int delta) {
    auto list = playlist(track);
    if (!list || clip < 0 || clip >= list->count() || list->is_blank(clip) || delta == 0)
        return false;
    std::unique_ptr<Mlt::Producer> cut(list->get_clip(clip));
    const int in = cut->get_in(), out = cut->get_out();
    const int mediaEnd = cut->parent().get_length() - 1;
    const bool last = clip == list->count() - 1;
    const int room = last ? INT_MAX : list->is_blank(clip + 1) ? list->clip_length(clip + 1) : 0;
    delta = qBound(in - out, delta, qMin(mediaEnd - out, room));
    if (delta == 0)
        return false;
    return edit([&] {
        list->resize_clip(clip, in, out + delta);
        {
            std::unique_ptr<Mlt::Producer> trimmed(list->get_clip(clip));
            retimeFilters(*trimmed);
        }
        if (!last) {
            if (list->is_blank(clip + 1))
                Timeline::resizeBlank(*list, clip + 1, -delta);
            else if (delta < 0)
                list->insert_blank(clip + 1, -delta - 1);
        }
        list->consolidate_blanks(0);
        return true;
    });
}

int Project::addTrack(bool audio) {
    int index = -1;
    edit([&] {
        index = addTrackNow(audio);
        normalizeVideoBlends();
        return true;
    });
    return index;
}

QList<int> Project::tracksOfKind(bool audio) const {
    QList<int> result;
    for (int t = 0; m_tractor && t < m_tractor->count(); ++t)
        if (!isBackground(t) && playlist(t) && isAudioTrack(t) == audio)
            result << t;
    return result;
}

void Project::normalizeVideoBlends() {
    static const QSet<QByteArray> blends{"qtblend", "frei0r.cairoblend", "cairoblend", "composite", "affine",
                                         "movit.overlay"};
    std::unique_ptr<Mlt::Field> field(m_tractor->field());
    const QList<int> video = tracksOfKind(false);
    QHash<int, std::shared_ptr<Mlt::Transition>> byTrack;
    QList<std::shared_ptr<Mlt::Transition>> stale;
    for (mlt_service service = mlt_service_producer(field->get_service()); service;
         service = mlt_service_producer(service)) {
        mlt_properties properties = MLT_SERVICE_PROPERTIES(service);
        if (qstrcmp(mlt_properties_get(properties, "mlt_type"), "transition") != 0)
            break;
        if (!blends.contains(mlt_properties_get(properties, "mlt_service")))
            continue;
        auto transition = std::make_shared<Mlt::Transition>(reinterpret_cast<mlt_transition>(service));
        const int b = transition->get_int("b_track");
        if (video.contains(b) && !byTrack.contains(b))
            byTrack.insert(b, transition);
        else
            stale << transition;
    }
    // Take them all out, then plant them back bottom to top: each planted
    // transition wraps the ones before it, so the last applies last and its
    // track lands on top.
    for (auto &transition : byTrack)
        mlt_field_disconnect_service(field->get_field(), transition->get_service());
    for (auto &transition : stale)
        mlt_field_disconnect_service(field->get_field(), transition->get_service());
    for (int track : video) {
        // A fresh copy each time: MLT will not plant a transition that is
        // still wired to the input it would get.
        auto old = byTrack.value(track);
        auto transition = std::make_shared<Mlt::Transition>(*m_profile, old ? old->get("mlt_service") : "qtblend");
        if (!transition->is_valid())
            continue;
        if (old) {
            transition->inherit(*old);
        } else {
            transition->set("compositing", 0);
            transition->set("distort", 0);
        }
        // Shotcut leaves the bottom track's blend disabled and outputs that
        // track as is, which hides anything blended under a new track below.
        transition->set("disable", 0);
        field->plant_transition(*transition, 0, track);
    }
}

bool Project::removeTrack(int track) {
    if (!playlist(track) || isBackground(track))
        return false;
    return edit([&] {
        // MLT shifts the transitions of later tracks down, but leaves the
        // ones on this track behind pointing at its neighbours, so take
        // those out first.
        std::unique_ptr<Mlt::Field> field(m_tractor->field());
        QList<mlt_service> doomed;
        for (mlt_service service = mlt_service_producer(field->get_service()); service;
             service = mlt_service_producer(service)) {
            mlt_properties properties = MLT_SERVICE_PROPERTIES(service);
            if (qstrcmp(mlt_properties_get(properties, "mlt_type"), "transition") != 0)
                break;
            if (mlt_properties_get_int(properties, "a_track") == track
                || mlt_properties_get_int(properties, "b_track") == track)
                doomed << service;
        }
        for (mlt_service service : doomed)
            mlt_field_disconnect_service(field->get_field(), service);
        m_tractor->remove_track(track);
        normalizeVideoBlends();
        return true;
    });
}

bool Project::moveTrack(int track, int toTrack) {
    if (track == toTrack || !playlist(track) || !playlist(toTrack) || isBackground(track) || isBackground(toTrack)
        || isAudioTrack(track) != isAudioTrack(toTrack))
        return false;
    return edit([&] {
        // The track positions stay where they are, with their transitions; the
        // playlists (clips, name, hide and mute) move between them.
        const QList<int> positions = tracksOfKind(isAudioTrack(track));
        QList<std::shared_ptr<Mlt::Playlist>> order;
        for (int position : positions)
            order << std::shared_ptr<Mlt::Playlist>(playlist(position).release());
        const int from = positions.indexOf(track), to = positions.indexOf(toTrack);
        order.move(from, to);
        // MLT will not connect a track that is still connected elsewhere, so
        // release every position first with an empty stand-in.
        for (int position : positions) {
            Mlt::Playlist placeholder(*m_profile);
            m_tractor->set_track(placeholder, position);
        }
        for (int i = 0; i < positions.size(); ++i)
            m_tractor->set_track(*order[i], positions[i]);
        normalizeVideoBlends();
        return true;
    });
}

bool Project::toggleHidden(int track) {
    auto list = playlist(track);
    if (!list || isBackground(track) || isAudioTrack(track))
        return false;
    return edit([&] {
        list->set("hide", list->get_int("hide") ^ 1);
        return true;
    });
}

bool Project::toggleMuted(int track) {
    auto list = playlist(track);
    if (!list || isBackground(track))
        return false;
    return edit([&] {
        list->set("hide", list->get_int("hide") ^ 2);
        return true;
    });
}

void Project::undo() {
    if (m_undo.isEmpty())
        return;
    m_redo.append(toXml());
    loadXml(m_undo.takeLast(), root());
    setDirty(true);
    emit historyChanged();
}

void Project::redo() {
    if (m_redo.isEmpty())
        return;
    m_undo.append(toXml());
    loadXml(m_redo.takeLast(), root());
    setDirty(true);
    emit historyChanged();
}

bool Project::save() {
    if (m_path.isEmpty())
        return fail(tr("Choose where to save the project first."));
    return saveAs(m_path);
}

bool Project::saveAs(const QString &target) {
    if (!m_tractor)
        return fail(tr("There is nothing to save yet."));
    QString path = target;
    if (QFileInfo(path).suffix().compare("mlt", Qt::CaseInsensitive) != 0)
        path += ".mlt";
    const QString xml = toXml(QFileInfo(path).absolutePath());
    // Written beside the target and renamed over it, so a crash mid-save
    // never leaves a half-written project.
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return fail(tr("%1 cannot be written: %2").arg(path, file.errorString()));
    file.write(xml.toUtf8());
    if (!file.commit())
        return fail(tr("%1 cannot be written: %2").arg(path, file.errorString()));
    setPath(QFileInfo(path).absoluteFilePath());
    setDirty(false);
    return true;
}

void Project::setPath(const QString &path) {
    if (path == m_path)
        return;
    m_path = path;
    emit pathChanged();
}

void Project::setDirty(bool dirty) {
    if (dirty == m_dirty)
        return;
    m_dirty = dirty;
    emit dirtyChanged();
}

std::unique_ptr<Mlt::Producer> Project::clipCut(int track, int clip) const {
    auto list = playlist(track);
    if (!list || clip < 0 || clip >= list->count() || list->is_blank(clip) || isBackground(track))
        return nullptr;
    return std::unique_ptr<Mlt::Producer>(list->get_clip(clip));
}

std::unique_ptr<Mlt::Filter> Project::findFilter(Mlt::Producer &cut, const char *name) const {
    Mlt::Producer parent = cut.parent();
    for (Mlt::Producer *owner : {&cut, &parent}) {
        for (int i = 0; i < owner->filter_count(); ++i) {
            std::unique_ptr<Mlt::Filter> filter(owner->filter(i));
            if (filter && qstrcmp(filter->get(kFilter), name) == 0)
                return filter;
        }
    }
    return nullptr;
}

int Project::fadeFrames(Mlt::Producer &cut, const char *name, bool in) const {
    auto filter = findFilter(cut, name);
    return filter ? qMax(1, filter->get_int(in ? kAnimIn : kAnimOut)) : 0;
}

void Project::splitClip(Mlt::Playlist &list, int clip, int position) {
    list.split_at(position);
    std::unique_ptr<Mlt::Producer> left(list.get_clip(clip)), right(list.get_clip(clip + 1));
    if (!left || !right)
        return;
    // MLT splits the cut but not its filters; Shotcut copies them across.
    if (right->filter_count() == 0)
        copyFilters(*left, *right);
    removeFilter(*left, "fadeOutBrightness", false);
    removeFilter(*left, "fadeOutVolume", false);
    removeFilter(*right, "fadeInBrightness", false);
    removeFilter(*right, "fadeInVolume", false);
    retimeFilters(*left);
    retimeFilters(*right);
}

void Project::removeFilter(Mlt::Producer &cut, const char *name, bool includeMedia) {
    Mlt::Producer parent = cut.parent();
    QList<Mlt::Producer *> owners{&cut};
    if (includeMedia)
        owners << &parent;
    for (Mlt::Producer *owner : owners) {
        for (int i = owner->filter_count() - 1; i >= 0; --i) {
            std::unique_ptr<Mlt::Filter> filter(owner->filter(i));
            if (filter && qstrcmp(filter->get(kFilter), name) == 0)
                owner->detach(*filter);
        }
    }
}

std::unique_ptr<Mlt::Filter> Project::ensureFilter(Mlt::Producer &cut, const char *name, const char *service) {
    if (auto existing = findFilter(cut, name))
        return existing;
    auto filter = std::make_unique<Mlt::Filter>(*m_profile, service);
    if (!filter->is_valid())
        return nullptr;
    filter->set(kFilter, name);
    // Shotcut fits a clip's filters to the clip.
    filter->set_in_and_out(cut.get_in(), cut.get_out());
    cut.attach(*filter);
    return filter;
}

void Project::writeFade(Mlt::Filter &filter, const QString &kind, int frames, int length) {
    const FadeSpec *spec = fadeSpec(kind);
    frames = qBound(2, frames, qMax(2, length));
    const double from = spec->audio ? -60 : 0, to = spec->audio ? 0 : 1;
    const char *property = spec->audio ? "level" : (filter.get_int("alpha") != 1 && filter.get("alpha") ? "alpha" : "level");
    if (!spec->audio && !filter.get("alpha"))
        filter.set("alpha", 1);
    QString animation;
    if (spec->in) {
        animation = QString("0=%1;%2=%3").arg(from).arg(frames - 1).arg(to);
        filter.set(kAnimIn, frames);
    } else {
        animation = QString("%1=%2;%3=%4").arg(length - frames).arg(to).arg(length - 1).arg(from);
        filter.set(kAnimOut, frames);
    }
    filter.set(property, animation.toUtf8().constData());
}

void Project::retimeFilters(Mlt::Producer &cut) {
    const int length = cut.get_playtime();
    for (int i = 0; i < cut.filter_count(); ++i) {
        std::unique_ptr<Mlt::Filter> filter(cut.filter(i));
        if (!filter || filter->get_int("_loader"))
            continue;
        filter->set_in_and_out(cut.get_in(), cut.get_out());
        const QString name = QString::fromUtf8(filter->get(kFilter));
        static const QHash<QString, QString> kinds{{"fadeInBrightness", "videoIn"},
                                                   {"fadeOutBrightness", "videoOut"},
                                                   {"fadeInVolume", "audioIn"},
                                                   {"fadeOutVolume", "audioOut"}};
        if (kinds.contains(name)) {
            const int frames = filter->get_int(name.startsWith("fadeIn") ? kAnimIn : kAnimOut);
            writeFade(*filter, kinds.value(name), frames > 0 ? qMin(frames, length) : qMin(length, qRound(fps())),
                      length);
        }
    }
}

QVariantMap Project::clipProperties(int track, int clip) const {
    auto cut = clipCut(track, clip);
    if (!cut)
        return {};
    Mlt::Producer parent = cut->parent();
    const QString resource = mediaResource(parent);
    auto frames = [&](const char *name, const char *anim) {
        auto filter = findFilter(*cut, name);
        return filter ? qMax(1, filter->get_int(anim)) : 0;
    };
    double gain = 0;
    if (auto filter = findFilter(*cut, "audioGain"))
        gain = filter->get_double("level");
    QVariantMap transform;
    if (auto filter = findFilter(*cut, "affineSizePosition")) {
        // Animated values report their first keyframe here.
        mlt_animation animation = filter->get_animation("transition.rect");
        mlt_rect rect = filter->anim_get_rect("transition.rect", 0);
        transform = QVariantMap{{"x", rect.x},
                                {"y", rect.y},
                                {"width", rect.w},
                                {"height", rect.h},
                                {"rotation", filter->anim_get_double("transition.fix_rotate_x", 0)},
                                {"animated", animation && mlt_animation_key_count(animation) > 1}};
    }
    const bool timewarp = qstrcmp(parent.get("mlt_service"), "timewarp") == 0;
    return QVariantMap{{"track", track},
                       {"clip", clip},
                       {"name", QFileInfo(resource).fileName().isEmpty() ? QString::fromUtf8(parent.get("mlt_service"))
                                                                         : QFileInfo(resource).fileName()},
                       {"resource", resource},
                       {"in", cut->get_in()},
                       {"out", cut->get_out()},
                       {"length", cut->get_playtime()},
                       {"speed", clipSpeed(parent)},
                       {"keepPitch", timewarp && parent.get_int("warp_pitch")},
                       {"canChangeSpeed", QString::fromUtf8(parent.get("mlt_service")).startsWith("avformat") || timewarp},
                       {"hasAudio", parent.get_int("audio_index") >= 0 && parent.get("audio_index")},
                       {"hasVideo", isAudioTrack(track) ? false : true},
                       {"mediaWidth", mediaSize(parent).width()},
                       {"mediaHeight", mediaSize(parent).height()},
                       {"gain", gain},
                       {"videoIn", frames("fadeInBrightness", kAnimIn)},
                       {"videoOut", frames("fadeOutBrightness", kAnimOut)},
                       {"audioIn", frames("fadeInVolume", kAnimIn)},
                       {"audioOut", frames("fadeOutVolume", kAnimOut)},
                       {"transform", transform}};
}

bool Project::setClipSpeed(int track, int clip, double speed, bool keepPitch) {
    auto list = playlist(track);
    auto cut = clipCut(track, clip);
    if (!cut)
        return false;
    speed = qBound(0.05, speed, 20.0);
    Mlt::Producer parent = cut->parent();
    const double oldSpeed = clipSpeed(parent);
    const bool oldPitch = parent.get_int("warp_pitch");
    if (qAbs(speed - oldSpeed) < 1e-4 && (speed == 1.0 || oldPitch == keepPitch))
        return false;
    const QString resource = mediaResource(parent);
    const QByteArray spec = qAbs(speed - 1.0) < 1e-4 ? resource.toUtf8()
                                                      : (QString::number(speed, 'g', 6) + ":" + resource).toUtf8();
    auto media = qAbs(speed - 1.0) < 1e-4 ? std::make_unique<Mlt::Producer>(*m_profile, spec.constData())
                                           : std::make_unique<Mlt::Producer>(*m_profile, "timewarp", spec.constData());
    if (!media->is_valid())
        return fail(tr("%1 cannot play at %2×.").arg(QFileInfo(resource).fileName()).arg(speed));
    // Keep what the media was told (streams, Shotcut's notes), not what it is.
    static const QStringList kept{"audio_index", "video_index", "astream", "vstream", "set.test_audio",
                                  "set.test_image", "force_aspect_ratio", "video_delay"};
    for (int i = 0; i < parent.count(); ++i) {
        const QString name = QString::fromUtf8(parent.get_name(i));
        if ((name.startsWith("shotcut:") && name != kCaption) || kept.contains(name))
            media->set(name.toUtf8().constData(), parent.get(i));
    }
    const QString file = QFileInfo(resource).fileName();
    media->set(kCaption, (qAbs(speed - 1.0) < 1e-4 ? file : QString("%1 (%2x)").arg(file).arg(speed)).toUtf8().constData());
    if (qAbs(speed - 1.0) >= 1e-4) {
        media->set("warp_pitch", keepPitch ? 1 : 0);
        media->set("shotcut:producer", parent.get("shotcut:producer") ? parent.get("shotcut:producer") : "avformat");
    }

    const int oldLength = cut->get_playtime();
    const int in = qMax(0, int(std::floor(cut->get_in() * oldSpeed / speed)));
    const int length = qMax(1, qRound(oldLength * oldSpeed / speed));
    const int out = qMin(media->get_length() - 1, in + length - 1);

    return edit([&] {
        Mlt::Producer replacement(media->cut(in, out));
        copyFilters(*cut, replacement);
        // Filters Shotcut put on the media itself (like Size, Position &
        // Rotate on a single-use clip) move to the new clip too.
        copyFilters(parent, replacement);
        list->remove(clip);
        list->insert(replacement, clip, in, out);
        const int delta = (out - in + 1) - oldLength;
        const bool last = clip == list->count() - 1;
        if (!last) {
            if (delta < 0)
                list->insert_blank(clip + 1, -delta - 1);
            else if (delta > 0 && list->is_blank(clip + 1))
                Timeline::resizeBlank(*list, clip + 1, -qMin(delta, list->clip_length(clip + 1)));
        }
        list->consolidate_blanks(0);
        std::unique_ptr<Mlt::Producer> placed(list->get_clip(clip));
        retimeFilters(*placed);
        return true;
    });
}

bool Project::setClipGain(int track, int clip, double decibels) {
    auto cut = clipCut(track, clip);
    if (!cut)
        return false;
    decibels = qBound(-70.0, decibels, 24.0);
    auto existing = findFilter(*cut, "audioGain");
    if (!existing && qAbs(decibels) < 0.05)
        return false;
    if (existing && qAbs(existing->get_double("level") - decibels) < 0.05)
        return false;
    return edit([&] {
        if (qAbs(decibels) < 0.05) {
            removeFilter(*cut, "audioGain");
            return true;
        }
        auto filter = ensureFilter(*cut, "audioGain", "volume");
        if (!filter)
            return false;
        filter->set("level", decibels);
        return true;
    });
}

bool Project::setClipFade(int track, int clip, const QString &kind, int frames) {
    const FadeSpec *spec = fadeSpec(kind);
    auto cut = clipCut(track, clip);
    if (!spec || !cut)
        return false;
    auto existing = findFilter(*cut, spec->name);
    if (!existing && frames <= 0)
        return false;
    if (existing && existing->get_int(spec->in ? kAnimIn : kAnimOut) == frames)
        return false;
    return edit([&] {
        if (frames <= 0) {
            removeFilter(*cut, spec->name);
            return true;
        }
        auto filter = ensureFilter(*cut, spec->name, spec->service);
        if (!filter)
            return false;
        filter->set_in_and_out(cut->get_in(), cut->get_out());
        writeFade(*filter, kind, frames, cut->get_playtime());
        return true;
    });
}

bool Project::applyTransform(Mlt::Producer &cut, double x, double y, double width, double height,
                             double rotation) {
    auto filter = ensureFilter(cut, "affineSizePosition", "affine");
    if (!filter)
        return false;
    if (!filter->get("transition.fill")) {
        // Shotcut's defaults for a new Size, Position & Rotate.
        filter->set("background", "color:#00000000");
        filter->set("transition.fill", 1);
        filter->set("transition.distort", 0);
        filter->set("transition.valign", "middle");
        filter->set("transition.halign", "center");
        filter->set("transition.threads", 0);
        filter->set(kAnimIn, 0);
        filter->set(kAnimOut, 0);
    }
    const QString rect = QString("%1 %2 %3 %4 1").arg(x, 0, 'g', 10).arg(y, 0, 'g', 10)
                             .arg(width, 0, 'g', 10).arg(height, 0, 'g', 10);
    filter->set("transition.rect", rect.toUtf8().constData());
    filter->set("transition.fix_rotate_x", rotation);
    return true;
}

bool Project::setClipTransform(int track, int clip, double x, double y, double width, double height,
                               double rotation) {
    auto cut = clipCut(track, clip);
    if (!cut || width < 1 || height < 1)
        return false;
    return edit([&] { return applyTransform(*cut, x, y, width, height, rotation); });
}

void Project::beginLiveEdit() {
    if (!m_tractor)
        return;
    m_liveBefore = toXml();
    m_liveChanged = false;
}

bool Project::liveClipTransform(int track, int clip, double x, double y, double width, double height,
                                double rotation) {
    auto cut = clipCut(track, clip);
    if (!cut || width < 1 || height < 1 || m_liveBefore.isEmpty())
        return false;
    m_tractor->lock();
    const bool changed = applyTransform(*cut, x, y, width, height, rotation);
    m_tractor->unlock();
    if (changed) {
        m_liveChanged = true;
        emit previewChanged();
    }
    return changed;
}

void Project::endLiveEdit() {
    const QString before = m_liveBefore;
    m_liveBefore.clear();
    if (!m_liveChanged || before.isEmpty())
        return;
    m_liveChanged = false;
    m_undo.append(before);
    if (m_undo.size() > kUndoLimit)
        m_undo.removeFirst();
    m_redo.clear();
    setDirty(true);
    emit historyChanged();
    emit timelineChanged();
}

bool Project::clearClipTransform(int track, int clip) {
    auto cut = clipCut(track, clip);
    if (!cut || !findFilter(*cut, "affineSizePosition"))
        return false;
    return edit([&] {
        removeFilter(*cut, "affineSizePosition");
        return true;
    });
}
