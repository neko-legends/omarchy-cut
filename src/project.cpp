#include "project.h"

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <algorithm>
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
                                     {"filters", clip->filter_count()}});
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
    // A snapshot keeps the profile it was taken with.
    const QByteArray data = xml.toUtf8();
    auto root = std::make_unique<Mlt::Producer>(*m_profile, "xml-string", data.constData());
    if (!root->is_valid())
        return fail(tr("The project could not be read."));
    m_root_directory = rootDirectory;
    return adoptRoot(std::move(root));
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
    // Files with sound and no picture (or only album art) go on audio tracks.
    bool audioOnly = false;
    if (QString::fromUtf8(producer->get("mlt_service")).startsWith("avformat")) {
        const int videoIndex = producer->get_int("video_index");
        const QByteArray prefix = QByteArray("meta.media.") + QByteArray::number(videoIndex);
        const QByteArray codec = producer->get((prefix + ".codec.name").constData());
        audioOnly = producer->get_int("audio_index") >= 0
                    && (videoIndex < 0 || codec.contains("jpeg") || codec == "png"
                        || producer->get_double((prefix + ".stream.frame_rate").constData()) > 1000);
    }
    return edit([&] {
        int target = track;
        if (!playlist(target) || isBackground(target)) {
            target = -1;
            for (int t = 0; t < m_tractor->count() && target < 0; ++t)
                if (!isBackground(t) && isAudioTrack(t) == audioOnly)
                    target = t;
            if (target < 0)
                target = addTrackNow(audioOnly);
        }
        auto list = playlist(target);
        list->append(*producer, producer->get_in(), producer->get_out());
        return true;
    });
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
        list->split_at(position);
        std::unique_ptr<Mlt::Producer> left(list->get_clip(clip)), right(list->get_clip(clip + 1));
        // MLT splits the cut but not its filters; Shotcut copies them across.
        if (left && right && right->filter_count() == 0)
            copyFilters(*left, *right);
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
            const int clip = clipAt(t, position);
            list->split_at(position);
            std::unique_ptr<Mlt::Producer> left(list->get_clip(clip)), right(list->get_clip(clip + 1));
            if (left && right && right->filter_count() == 0)
                copyFilters(*left, *right);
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
        return true;
    });
    return index;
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
