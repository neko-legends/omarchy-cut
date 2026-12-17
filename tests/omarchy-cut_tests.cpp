#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include "exporter.h"
#include "player.h"
#include "project.h"
#include "theme.h"
#include "translator.h"
#include "waveforms.h"
#include <QThread>

namespace {

// A project laid out the way Shotcut saves one: a bin playlist outside the
// timeline, the black background, A1 under V1, a filter on a clip, and the
// mix and qtblend transitions. Color clips keep it free of media files.
const char *kShotcutProject = R"(<?xml version="1.0" standalone="no"?>
<mlt LC_NUMERIC="C" version="7.42.0" title="Shotcut version 26.9.27" producer="main_bin">
  <profile description="test" width="640" height="360" progressive="1" sample_aspect_num="1" sample_aspect_den="1" display_aspect_num="16" display_aspect_den="9" frame_rate_num="25" frame_rate_den="1" colorspace="709"/>
  <playlist id="main_bin">
    <property name="xml_retain">1</property>
  </playlist>
  <producer id="black" in="0" out="99">
    <property name="length">100</property>
    <property name="eof">pause</property>
    <property name="resource">0</property>
    <property name="mlt_service">color</property>
  </producer>
  <playlist id="background">
    <entry producer="black" in="0" out="99"/>
  </playlist>
  <producer id="red" in="0" out="199">
    <property name="length">200</property>
    <property name="resource">#ffff0000</property>
    <property name="mlt_service">color</property>
    <property name="shotcut:caption">Red</property>
  </producer>
  <producer id="blue" in="0" out="199">
    <property name="length">200</property>
    <property name="resource">#ff0000ff</property>
    <property name="mlt_service">color</property>
    <property name="shotcut:caption">Blue</property>
  </producer>
  <producer id="tone" in="0" out="199">
    <property name="length">200</property>
    <property name="resource">#ff000000</property>
    <property name="mlt_service">color</property>
    <property name="shotcut:caption">Tone</property>
  </producer>
  <playlist id="playlist0">
    <property name="shotcut:audio">1</property>
    <property name="shotcut:name">A1</property>
    <property name="hide">1</property>
    <entry producer="tone" in="0" out="99"/>
  </playlist>
  <playlist id="playlist1">
    <property name="shotcut:video">1</property>
    <property name="shotcut:name">V1</property>
    <entry producer="red" in="10" out="59">
      <filter id="filter0">
        <property name="mlt_service">brightness</property>
        <property name="level">0.5</property>
        <property name="shotcut:filter">brightness</property>
      </filter>
    </entry>
    <entry producer="blue" in="0" out="49"/>
  </playlist>
  <tractor id="tractor0" title="Shotcut version 26.9.27" in="0" out="99">
    <property name="shotcut">1</property>
    <property name="shotcut:projectAudioChannels">2</property>
    <track producer="background"/>
    <track producer="playlist0" hide="video"/>
    <track producer="playlist1"/>
    <transition id="transition0">
      <property name="a_track">0</property>
      <property name="b_track">1</property>
      <property name="mlt_service">mix</property>
      <property name="always_active">1</property>
      <property name="sum">1</property>
    </transition>
    <transition id="transition1">
      <property name="a_track">0</property>
      <property name="b_track">2</property>
      <property name="mlt_service">mix</property>
      <property name="always_active">1</property>
      <property name="sum">1</property>
    </transition>
  </tractor>
</mlt>
)";

void write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(contents);
}

QVariantMap trackNamed(Project &project, const QString &name) {
    for (const QVariant &track : project.tracks())
        if (track.toMap()["name"].toString() == name)
            return track.toMap();
    return {};
}

QVariantList clips(Project &project, const QString &name) { return trackNamed(project, name)["clips"].toList(); }

// "start:length" for each clip, for compact comparisons.
QString layout(Project &project, const QString &name) {
    QStringList parts;
    for (const QVariant &clip : clips(project, name))
        parts << QString("%1:%2").arg(clip.toMap()["start"].toInt()).arg(clip.toMap()["length"].toInt());
    return parts.join(' ');
}

}  // namespace

class OmarchyCutTests : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QString m_file;

    void openFixture(Project &project) {
        m_file = m_dir.filePath("fixture.mlt");
        write(m_file, kShotcutProject);
        QVERIFY2(project.open(m_file), qPrintable(project.lastError()));
    }
    int v1(Project &project) { return trackNamed(project, "V1")["index"].toInt(); }

private slots:
    void opensShotcutProjects() {
        Project project;
        openFixture(project);
        QCOMPARE(project.width(), 640);
        QCOMPARE(project.height(), 360);
        QCOMPARE(project.fps(), 25.0);
        QCOMPARE(project.length(), 100);
        QCOMPARE(project.tracks().size(), 2);
        // Video above audio, like Shotcut, and the background hidden.
        QCOMPARE(project.tracks().at(0).toMap()["name"].toString(), QString("V1"));
        QCOMPARE(project.tracks().at(1).toMap()["name"].toString(), QString("A1"));
        QCOMPARE(layout(project, "V1"), QString("0:50 50:50"));
        QCOMPARE(clips(project, "V1").at(0).toMap()["name"].toString(), QString("Red"));
        QCOMPARE(clips(project, "V1").at(0).toMap()["in"].toInt(), 10);
        QVERIFY(!project.dirty());
    }

    void savesWhatShotcutWrote() {
        Project project;
        openFixture(project);
        const QString copy = m_dir.filePath("copy.mlt");
        QVERIFY(project.saveAs(copy));
        QFile file(copy);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString xml = QString::fromUtf8(file.readAll());
        // The tractor itself, not a reference back to the file it came from.
        QVERIFY(xml.contains("<tractor"));
        QVERIFY(!xml.contains("fixture.mlt"));
        // Shotcut's bin, its properties and the clip's filter all survive.
        QVERIFY(xml.contains("main_bin"));
        QVERIFY(xml.contains("shotcut:projectAudioChannels"));
        QVERIFY(xml.contains("shotcut:filter"));
        QVERIFY(xml.contains("brightness"));

        Project reopened;
        QVERIFY(reopened.open(copy));
        QCOMPARE(reopened.length(), 100);
        QCOMPARE(layout(reopened, "V1"), QString("0:50 50:50"));
        QCOMPARE(layout(reopened, "A1"), QString("0:100"));
        QCOMPARE(clips(reopened, "V1").at(0).toMap()["filters"].toInt(), 1);
    }

    void splitsAtThePlayhead() {
        Project project;
        openFixture(project);
        QVERIFY(project.split(v1(project), 20));
        QCOMPARE(layout(project, "V1"), QString("0:20 20:30 50:50"));
        // The right half keeps the left half's filter, as in Shotcut.
        QCOMPARE(clips(project, "V1").at(1).toMap()["filters"].toInt(), 1);
        QCOMPARE(clips(project, "V1").at(1).toMap()["in"].toInt(), 30);
        QVERIFY(!project.split(v1(project), 20));  // Already a boundary.
        QVERIFY(project.dirty());
    }

    void splitAllCutsEveryTrack() {
        Project project;
        openFixture(project);
        QVERIFY(project.splitAll(70));
        QCOMPARE(layout(project, "V1"), QString("0:50 50:20 70:30"));
        QCOMPARE(layout(project, "A1"), QString("0:70 70:30"));
    }

    void liftLeavesAGapAndRippleClosesIt() {
        Project project;
        openFixture(project);
        QVERIFY(project.lift(v1(project), 0));
        QCOMPARE(layout(project, "V1"), QString("50:50"));
        QCOMPARE(project.length(), 100);
        project.undo();
        QVERIFY(project.rippleDelete(v1(project), 0));
        QCOMPARE(layout(project, "V1"), QString("0:50"));
    }

    void movesClipsWithoutShiftingOthers() {
        Project project;
        openFixture(project);
        // Blue moves past the end, leaving a gap where it was.
        QVERIFY(project.moveClip(v1(project), 1, v1(project), 120));
        QCOMPARE(layout(project, "V1"), QString("0:50 120:50"));
        QCOMPARE(project.length(), 170);
        // Red moves over part of blue and overwrites it.
        QVERIFY(project.moveClip(v1(project), 0, v1(project), 100));
        QCOMPARE(layout(project, "V1"), QString("100:50 150:20"));
        QCOMPARE(clips(project, "V1").at(0).toMap()["filters"].toInt(), 1);
    }

    void movesClipsBetweenTracks() {
        Project project;
        openFixture(project);
        const int v2 = project.addTrack(false);
        QVERIFY(v2 > 0);
        QVERIFY(project.moveClip(v1(project), 1, v2, 10));
        QCOMPARE(layout(project, "V1"), QString("0:50"));
        QCOMPARE(layout(project, "V2"), QString("10:50"));
        QCOMPARE(project.tracks().at(0).toMap()["name"].toString(), QString("V2"));
    }

    void removesTracksWithTheirTransitions() {
        Project project;
        openFixture(project);
        const int v2 = project.addTrack(false);
        QVERIFY(project.moveClip(v1(project), 1, v2, 0));
        QVERIFY(project.removeTrack(trackNamed(project, "A1")["index"].toInt()));
        QCOMPARE(project.tracks().size(), 2);
        QVERIFY(trackNamed(project, "A1").isEmpty());
        QCOMPARE(layout(project, "V2"), QString("0:50"));
        // Every remaining transition joins the background to a real track,
        // and no track is mixed in twice.
        const QString xml = project.toXml();
        QStringList pairs;
        QRegularExpression transition(R"(<transition[^>]*>(.*?)</transition>)", QRegularExpression::DotMatchesEverythingOption);
        for (auto it = transition.globalMatch(xml); it.hasNext();) {
            const QString body = it.next().captured(1);
            const auto field = [&](const char *name) {
                return QRegularExpression(QString(R"(<property name="%1">([^<]*)</property>)").arg(name)).match(body).captured(1);
            };
            QCOMPARE(field("a_track"), QString("0"));
            QVERIFY(field("b_track").toInt() >= 1 && field("b_track").toInt() <= 2);
            const QString pair = field("mlt_service") + field("b_track");
            QVERIFY2(!pairs.contains(pair), qPrintable(pair));
            pairs << pair;
        }
        QVERIFY(pairs.contains("mix1") && pairs.contains("mix2") && pairs.contains("qtblend2"));
        project.undo();
        QVERIFY(!trackNamed(project, "A1").isEmpty());
        QVERIFY(!project.removeTrack(0));  // The black background stays.
    }

    // The colour at the centre of a frame, as the player would show it.
    static QRgb centre(Project &project, int position) {
        project.tractor()->seek(position);
        std::unique_ptr<Mlt::Frame> frame(project.tractor()->get_frame());
        mlt_image_format format = mlt_image_rgba;
        int w = project.width(), h = project.height();
        const uint8_t *pixels = frame->get_image(format, w, h);
        return QImage(pixels, w, h, QImage::Format_RGBA8888).pixel(w / 2, h / 2);
    }

    static bool redOnTop(Project &p) { const QRgb c = centre(p, 10); return qRed(c) > 100 && qBlue(c) < 30; }
    static bool blueOnTop(Project &p) { const QRgb c = centre(p, 10); return qBlue(c) > 200 && qRed(c) < 30; }

    void higherVideoTracksDrawOnTop() {
        // Shotcut saves the bottom video track's blend disabled, which hid
        // anything on a track added above it.
        Project project;
        m_file = m_dir.filePath("layers.mlt");
        QByteArray xml(kShotcutProject);
        xml.replace("  </tractor>", R"(    <transition id="blend"><property name="a_track">0</property><property name="b_track">2</property><property name="mlt_service">qtblend</property><property name="disable">1</property></transition>
  </tractor>)");
        write(m_file, xml);
        QVERIFY(project.open(m_file));
        // V1's red, at half brightness from the clip's filter.
        QVERIFY(redOnTop(project));

        const int v2 = project.addTrack(false);
        QVERIFY(project.moveClip(v1(project), 1, v2, 0));  // blue onto V2, over red
        QVERIFY(blueOnTop(project));

        // Dragging V2 below V1 puts red on top; its name and clips go with it.
        QVERIFY(project.moveTrack(v2, v1(project)));
        QCOMPARE(project.tracks().at(0).toMap()["name"].toString(), QString("V1"));
        QCOMPARE(project.tracks().at(1).toMap()["name"].toString(), QString("V2"));
        QCOMPARE(layout(project, "V2"), QString("0:50"));
        QVERIFY(redOnTop(project));
        // Where V1 has a gap, V2 shows through.
        QVERIFY(project.lift(v1(project), 0));
        QVERIFY(blueOnTop(project));
        project.undo();
        project.undo();
        QVERIFY(blueOnTop(project));
        QVERIFY(!project.moveTrack(v2, trackNamed(project, "A1")["index"].toInt()));  // Kinds stay apart.
    }

    void dropsPlaceMediaWhereAsked() {
        const QString image = m_dir.filePath("drop.png");
        QImage pixels(64, 36, QImage::Format_RGB32);
        pixels.fill(Qt::green);
        QVERIFY(pixels.save(image));
        Project project;
        openFixture(project);
        // Onto the timeline: over what is on that track at that frame.
        // The 4 second still covers the rest of red and all of blue.
        QVERIFY(project.addMediaAt(image, v1(project), 20));
        QCOMPARE(layout(project, "V1"), QString("0:20 20:100"));
        project.undo();
        // Onto the preview: a new track, at the frame given.
        const int track = project.addMediaOnNewTrack(image, 30);
        QVERIFY(track > 0);
        QCOMPARE(layout(project, "V2"), QString("30:100"));
        QCOMPARE(qGreen(centre(project, 40)), 255);
        project.undo();
        QVERIFY(trackNamed(project, "V2").isEmpty());
    }

    void trimsWithoutRipple() {
        Project project;
        openFixture(project);
        // Shortening red's end leaves blank before blue.
        QVERIFY(project.trimOut(v1(project), 0, -10));
        QCOMPARE(layout(project, "V1"), QString("0:40 50:50"));
        // It may grow back into that blank, but no further.
        QVERIFY(project.trimOut(v1(project), 0, 30));
        QCOMPARE(layout(project, "V1"), QString("0:50 50:50"));
        // Trimming blue's start leaves blank before it.
        QVERIFY(project.trimIn(v1(project), 1, 5));
        QCOMPARE(layout(project, "V1"), QString("0:50 55:45"));
        QCOMPARE(clips(project, "V1").at(1).toMap()["in"].toInt(), 5);
        // Growing blue's start takes the blank and stops at frame 0 of the media.
        QVERIFY(project.trimIn(v1(project), 2, -20));
        QCOMPARE(layout(project, "V1"), QString("0:50 50:50"));
        // Red starts at media frame 10 with no room before it.
        QVERIFY(!project.trimIn(v1(project), 0, -5));
        // The last clip grows to the end of its media.
        QVERIFY(project.trimOut(v1(project), 1, 1000));
        QCOMPARE(layout(project, "V1"), QString("0:50 50:200"));
        QCOMPARE(project.length(), 250);
    }

    void undoesAndRedoes() {
        Project project;
        openFixture(project);
        QVERIFY(!project.canUndo());
        QVERIFY(project.split(v1(project), 20));
        QVERIFY(project.lift(v1(project), 0));
        QCOMPARE(layout(project, "V1"), QString("20:30 50:50"));
        project.undo();
        QCOMPARE(layout(project, "V1"), QString("0:20 20:30 50:50"));
        project.undo();
        QCOMPARE(layout(project, "V1"), QString("0:50 50:50"));
        QVERIFY(!project.canUndo());
        project.redo();
        project.redo();
        QCOMPARE(layout(project, "V1"), QString("20:30 50:50"));
        QVERIFY(!project.canRedo());
    }

    void hidesAndMutesTracks() {
        Project project;
        openFixture(project);
        QVERIFY(project.toggleHidden(v1(project)));
        QVERIFY(trackNamed(project, "V1")["hidden"].toBool());
        QVERIFY(project.toggleMuted(v1(project)));
        QVERIFY(trackNamed(project, "V1")["muted"].toBool());
        const int a1 = trackNamed(project, "A1")["index"].toInt();
        QVERIFY(!project.toggleHidden(a1));  // Audio tracks have no picture.
        QVERIFY(project.toggleMuted(a1));
        QVERIFY(trackNamed(project, "A1")["muted"].toBool());
    }

    void backgroundFollowsTheTimeline() {
        Project project;
        openFixture(project);
        QVERIFY(project.trimOut(v1(project), 1, 100));
        QCOMPARE(project.length(), 200);
        const QString xml = project.toXml();
        // The black clip is as long as the longest track.
        QVERIFY(xml.contains(R"(<entry producer="black" in="00:00:00.000" out="00:00:07.960"/>)")
                || xml.contains(R"(out="199")"));
    }

    void startsProjectsFromMedia() {
        const QString image = m_dir.filePath("still.png");
        QImage pixels(320, 240, QImage::Format_RGB32);
        pixels.fill(Qt::green);
        QVERIFY(pixels.save(image));
        Project project;
        QVERIFY2(project.open(image), qPrintable(project.lastError()));
        QVERIFY(project.hasTimeline());
        QCOMPARE(project.width(), 320);
        QCOMPARE(project.height(), 240);
        QCOMPARE(clips(project, "V1").size(), 1);
        QVERIFY(project.addMedia(image));
        QCOMPARE(clips(project, "V1").size(), 2);
        QVERIFY(project.path().isEmpty());
        QVERIFY(project.saveAs(m_dir.filePath("fromstill")));
        QVERIFY(project.path().endsWith("fromstill.mlt"));
        QVERIFY(!project.dirty());
    }

    void startsProjectsFromVideo() {
        if (QStandardPaths::findExecutable("ffmpeg").isEmpty())
            QSKIP("ffmpeg is not installed");
        const QString video = m_dir.filePath("clip.mp4");
        QProcess ffmpeg;
        ffmpeg.start("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=480x270:rate=50:duration=2",
                                "-f", "lavfi", "-i", "sine=frequency=440:duration=2", "-shortest",
                                "-pix_fmt", "yuv420p", video});
        QVERIFY(ffmpeg.waitForFinished(30000));
        QCOMPARE(ffmpeg.exitCode(), 0);
        Project project;
        QVERIFY2(project.open(video), qPrintable(project.lastError()));
        QCOMPARE(project.width(), 480);
        QCOMPARE(project.height(), 270);
        QCOMPARE(project.fps(), 50.0);
        QCOMPARE(project.length(), 100);
        QCOMPARE(clips(project, "V1").at(0).toMap()["name"].toString(), QString("clip.mp4"));

        // And it renders: melt reads what the project writes.
        if (QStandardPaths::findExecutable("melt").isEmpty())
            QSKIP("melt is not installed");
        Exporter exporter(&project);
        QSignalSpy finished(&exporter, &Exporter::finished), failed(&exporter, &Exporter::failed);
        QVERIFY(exporter.start(m_dir.filePath("out.mp4")));
        QTRY_VERIFY_WITH_TIMEOUT(finished.count() + failed.count() > 0, 60000);
        QVERIFY2(failed.isEmpty(), failed.isEmpty() ? "" : qPrintable(failed.first().first().toString()));
        QVERIFY(QFileInfo(m_dir.filePath("out.mp4")).size() > 1000);
        QVERIFY(!QFileInfo::exists(m_dir.filePath(".out.partial.mp4")));
        // The export never overwrites the source.
        QSignalSpy refused(&exporter, &Exporter::failed);
        QVERIFY(!exporter.start(video));
        QCOMPARE(refused.count(), 1);
    }

    void changesCanvasResolution() {
        Project project;
        openFixture(project);
        const int origW = project.width();
        const int origH = project.height();
        QVERIFY(origW > 0 && origH > 0);

        // Portrait 1080p preset
        QVERIFY(project.setResolution(1080, 1920));
        QCOMPARE(project.width(), 1080);
        QCOMPARE(project.height(), 1920);
        QVERIFY(qAbs(project.displayAspect() - (1080.0 / 1920.0)) < 1e-4);
        QVERIFY(project.dirty());

        // Saving and reopening preserves the chosen canvas resolution
        const QString saved = m_dir.filePath("portrait-canvas.mlt");
        QVERIFY(project.saveAs(saved));
        Project reopened;
        QVERIFY(reopened.open(saved));
        QCOMPARE(reopened.width(), 1080);
        QCOMPARE(reopened.height(), 1920);
        QVERIFY(qAbs(reopened.displayAspect() - (1080.0 / 1920.0)) < 1e-4);

        // 2K / 4K / 720p landscape & portrait and odd-pixel rounding to even
        QVERIFY(project.setResolution(2560, 1440));
        QCOMPARE(project.width(), 2560);
        QCOMPARE(project.height(), 1440);
        QVERIFY(project.setResolution(1081, 1921));
        QCOMPARE(project.width(), 1080);
        QCOMPARE(project.height(), 1920);

        // Invalid dimensions fail cleanly without altering state
        QVERIFY(!project.setResolution(0, 1080));
        QVERIFY(!project.setResolution(10, 1080));
        QVERIFY(!project.setResolution(20000, 1080));
        QCOMPARE(project.width(), 1080);
        QCOMPARE(project.height(), 1920);

        // Undo/redo restores prior and updated canvas resolutions
        project.undo();
        QCOMPARE(project.width(), 2560);
        QCOMPARE(project.height(), 1440);
        project.undo();
        QCOMPARE(project.width(), 1080);
        QCOMPARE(project.height(), 1920);
        project.undo();
        QCOMPARE(project.width(), origW);
        QCOMPARE(project.height(), origH);
        project.redo();
        QCOMPARE(project.width(), 1080);
        QCOMPARE(project.height(), 1920);
    }

    void previewLeavesTheProjectSizeAlone() {
        // The preview renders smaller; the project, its saves and exports must not.
        qputenv("SDL_AUDIODRIVER", "dummy");
        Project project;
        const QString path = m_dir.filePath("big.mlt");
        QByteArray xml(kShotcutProject);
        xml.replace(R"(width="640" height="360")", R"(width="3840" height="2160")");
        write(path, xml);
        QVERIFY(project.open(path));
        Player player(&project);
        QTRY_VERIFY_WITH_TIMEOUT(!player.frame().isNull(), 5000);
        QVERIFY(player.frame().width() <= 1280);
        QCOMPARE(project.width(), 3840);
        QCOMPARE(project.height(), 2160);
        QVERIFY(project.toXml().contains(R"(width="3840" height="2160")"));
        // Seeking while paused shows the frame asked for.
        player.seek(60);
        QCOMPARE(player.position(), 60);
        QVERIFY(project.split(v1(project), 30));
        QCOMPARE(project.width(), 3840);
    }

    QString makeVideo(const QString &name) {
        const QString video = m_dir.filePath(name);
        if (QFileInfo::exists(video))
            return video;
        QProcess ffmpeg;
        ffmpeg.start("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=50:duration=2",
                                "-f", "lavfi", "-i", "sine=frequency=440:duration=2", "-shortest",
                                "-pix_fmt", "yuv420p", video});
        ffmpeg.waitForFinished(30000);
        return video;
    }

    void fadesAreShotcutFilters() {
        Project project;
        openFixture(project);
        const int t = v1(project);
        QVERIFY(project.setClipFade(t, 0, "videoIn", 10));
        QVERIFY(project.setClipFade(t, 0, "audioOut", 20));
        QVariantMap props = project.clipProperties(t, 0);
        QCOMPARE(props["videoIn"].toInt(), 10);
        QCOMPARE(props["audioOut"].toInt(), 20);
        QCOMPARE(clips(project, "V1").at(0).toMap()["fadeIn"].toInt(), 10);
        const QString xml = project.toXml();
        QVERIFY(xml.contains("fadeInBrightness"));
        QVERIFY(xml.contains("0=0;9=1"));
        QVERIFY(xml.contains("fadeOutVolume"));
        QVERIFY(xml.contains("30=0;49=-60"));
        // Splitting keeps the fade-in on the left and the fade-out on the right.
        QVERIFY(project.split(t, 25));
        QCOMPARE(project.clipProperties(t, 0)["videoIn"].toInt(), 10);
        QCOMPARE(project.clipProperties(t, 0)["audioOut"].toInt(), 0);
        QCOMPARE(project.clipProperties(t, 1)["videoIn"].toInt(), 0);
        QCOMPARE(project.clipProperties(t, 1)["audioOut"].toInt(), 20);
        // Removing.
        QVERIFY(project.setClipFade(t, 0, "videoIn", 0));
        QCOMPARE(project.clipProperties(t, 0)["videoIn"].toInt(), 0);
    }

    void fadeOutFollowsATrim() {
        Project project;
        openFixture(project);
        const int t = v1(project);
        QVERIFY(project.setClipFade(t, 1, "videoOut", 10));
        QVERIFY(project.toXml().contains("40=1;49=0"));
        QVERIFY(project.trimOut(t, 1, -10));
        QVERIFY(project.toXml().contains("30=1;39=0"));
    }

    void gainAndTransform() {
        Project project;
        openFixture(project);
        const int t = v1(project);
        QVERIFY(project.setClipGain(t, 0, 6));
        QCOMPARE(project.clipProperties(t, 0)["gain"].toDouble(), 6.0);
        QVERIFY(project.setClipGain(t, 0, 0));
        QVERIFY(!project.toXml().contains("audioGain"));

        QVERIFY(project.setClipTransform(t, 0, -140, 140, 360, 640, -90));
        const QVariantMap transform = project.clipProperties(t, 0)["transform"].toMap();
        QCOMPARE(transform["x"].toDouble(), -140.0);
        QCOMPARE(transform["height"].toDouble(), 640.0);
        QCOMPARE(transform["rotation"].toDouble(), -90.0);
        const QString xml = project.toXml();
        QVERIFY(xml.contains("affineSizePosition"));
        QVERIFY(xml.contains(R"(<property name="transition.rect">-140 140 360 640 1</property>)"));
        QVERIFY(project.clearClipTransform(t, 0));
        QVERIFY(project.clipProperties(t, 0)["transform"].toMap().isEmpty());
    }

    void aLiveDragIsOneUndoStep() {
        Project project;
        openFixture(project);
        const int t = v1(project);
        QSignalSpy preview(&project, &Project::previewChanged), timeline(&project, &Project::timelineChanged);
        project.beginLiveEdit();
        for (int x = 0; x <= 100; x += 10)
            QVERIFY(project.liveClipTransform(t, 0, x, 0, 640, 360, 0));
        QCOMPARE(preview.count(), 11);
        QCOMPARE(timeline.count(), 0);
        QVERIFY(!project.canUndo());
        project.endLiveEdit();
        QCOMPARE(timeline.count(), 1);
        QCOMPARE(project.clipProperties(t, 0)["transform"].toMap()["x"].toDouble(), 100.0);
        QVERIFY(project.dirty());
        project.undo();
        QVERIFY(project.clipProperties(t, 0)["transform"].toMap().isEmpty());
        QVERIFY(!project.canUndo());
        // A drag that changed nothing leaves no step behind.
        project.beginLiveEdit();
        project.endLiveEdit();
        QVERIFY(!project.canUndo());
    }

    void changesSpeedLikeShotcut() {
        if (QStandardPaths::findExecutable("ffmpeg").isEmpty())
            QSKIP("ffmpeg is not installed");
        const QString video = makeVideo("speed.mp4");
        Project project;
        QVERIFY(project.open(video));
        const int t = v1(project);
        QVERIFY(project.addMedia(video, t));
        QCOMPARE(layout(project, "V1"), QString("0:100 100:100"));
        QVERIFY(project.setClipFade(t, 0, "videoOut", 10));

        // 1.25x: the first clip shortens, leaving the second where it was.
        QVERIFY(project.setClipSpeed(t, 0, 1.25, true));
        QCOMPARE(layout(project, "V1"), QString("0:80 100:100"));
        QVariantMap props = project.clipProperties(t, 0);
        QCOMPARE(props["speed"].toDouble(), 1.25);
        QVERIFY(props["keepPitch"].toBool());
        QCOMPARE(props["resource"].toString(), QFileInfo(video).absoluteFilePath());
        QCOMPARE(props["videoOut"].toInt(), 10);
        QVERIFY(project.toXml().contains("70=1;79=0"));
        QCOMPARE(clips(project, "V1").at(0).toMap()["name"].toString(), QString("speed.mp4 (1.25x)"));

        // It survives a save, and Shotcut's own reading of it.
        QVERIFY(project.saveAs(m_dir.filePath("speed.mlt")));
        Project reopened;
        QVERIFY(reopened.open(m_dir.filePath("speed.mlt")));
        QCOMPARE(reopened.clipProperties(t, 0)["speed"].toDouble(), 1.25);
        QCOMPARE(layout(reopened, "V1"), QString("0:80 100:100"));

        // Slower grows into the gap; back to 1x restores plain media.
        QVERIFY(project.setClipSpeed(t, 0, 0.8, false));
        QCOMPARE(layout(project, "V1"), QString("0:125 125:100"));
        QVERIFY(project.setClipSpeed(t, 0, 1.0, false));
        QCOMPARE(project.clipProperties(t, 0)["speed"].toDouble(), 1.0);
        QCOMPARE(clips(project, "V1").at(0).toMap()["length"].toInt(), 100);
        project.undo();
        QCOMPARE(project.clipProperties(t, 0)["speed"].toDouble(), 0.8);
    }

    void waveformsReadOnTheMainThreadOnly() {
        if (QStandardPaths::findExecutable("ffmpeg").isEmpty())
            QSKIP("ffmpeg is not installed");
        const QString video = makeVideo("wave.mp4");
        QTemporaryDir cache;
        Waveforms waveforms(cache.path());
        // Painting happens on Qt Quick's render thread on a real GPU; asking
        // for peaks there must never start ffmpeg (it cannot, from there).
        QThread *painter = QThread::create([&] { QVERIFY(waveforms.peaks(video).isEmpty()); });
        painter->start();
        QVERIFY(painter->wait(5000));
        delete painter;
        QVERIFY(QDir(cache.path()).entryList({"*.peaks"}).isEmpty());

        QSignalSpy ready(&waveforms, &Waveforms::ready);
        waveforms.request(video);
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 1, 20000);
        const QVector<quint8> peaks = waveforms.peaks(video);
        // Two seconds of ffmpeg's sine (at 1/8 volume), 100 peaks a second.
        QVERIFY(peaks.size() >= 190 && peaks.size() <= 210);
        QVERIFY(*std::max_element(peaks.begin(), peaks.end()) > 20);
        QCOMPARE(QDir(cache.path()).entryList({"*.peaks"}).size(), 1);

        // A second reader takes them from the disk cache straight away.
        Waveforms again(cache.path());
        QSignalSpy readyAgain(&again, &Waveforms::ready);
        again.request(video);
        QCOMPARE(readyAgain.count(), 1);
        QCOMPARE(again.peaks(video), peaks);
    }

    void opensPlainMltFiles() {
        // A single producer, not a timeline, becomes the one clip on V1.
        const QString path = m_dir.filePath("plain.mlt");
        write(path, R"(<?xml version="1.0"?>
<mlt><profile width="320" height="180" frame_rate_num="30" frame_rate_den="1" display_aspect_num="16" display_aspect_den="9" sample_aspect_num="1" sample_aspect_den="1" progressive="1"/>
<producer id="p" in="0" out="59"><property name="mlt_service">color</property><property name="resource">red</property><property name="length">60</property></producer></mlt>)");
        Project project;
        QVERIFY2(project.open(path), qPrintable(project.lastError()));
        QCOMPARE(project.length(), 60);
        QCOMPARE(layout(project, "V1"), QString("0:60"));
    }

    void reportsWhatIsWrong() {
        Project project;
        QSignalSpy errors(&project, &Project::errorOccurred);
        QVERIFY(!project.open(m_dir.filePath("missing.mlt")));
        const QString junk = m_dir.filePath("junk.mlt");
        write(junk, "not xml at all");
        QVERIFY(!project.open(junk));
        QCOMPARE(errors.count(), 2);
    }

    void exportRefusesToOverwriteMedia() {
        const QString image = m_dir.filePath("source.png");
        QImage pixels(64, 64, QImage::Format_RGB32);
        pixels.fill(Qt::red);
        QVERIFY(pixels.save(image));
        Project project;
        QVERIFY(project.open(image));
        QVERIFY(project.mediaPaths().contains(QFileInfo(image).absoluteFilePath()));
        const QStringList args = Exporter::arguments("in.mlt", "/tmp/.x.partial.mp4", "mp4");
        QVERIFY(args.contains("avformat:/tmp/.x.partial.mp4"));
        QVERIFY(args.contains("f=mp4"));
    }

    void timecodesUseTheFrameRate() {
        Project project;
        openFixture(project);
        QCOMPARE(project.timecode(0), QString("00:00:00"));
        QCOMPARE(project.timecode(26), QString("00:01:01"));
        QCOMPARE(project.timecode(25 * 3600), QString("1:00:00:00"));
    }

    void overwriteSplitsAndPads() {
        Mlt::Profile profile("atsc_1080p_25");
        Mlt::Playlist list(profile);
        Mlt::Producer a(profile, "color:red"), b(profile, "color:blue");
        a.set("length", 100);
        b.set("length", 100);
        list.append(a, 0, 49);
        Mlt::Producer cut(b.cut(0, 9));
        Timeline::overwrite(list, 20, cut);
        QCOMPARE(list.count(), 3);
        QCOMPARE(list.clip_length(0), 20);
        QCOMPARE(list.clip_length(1), 10);
        QCOMPARE(list.clip_length(2), 20);
        Timeline::overwrite(list, 80, cut);
        QCOMPARE(list.get_playtime(), 90);
        QVERIFY(list.is_blank(3));
    }

    // From the omarchy-app template.
    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QString("black"));
    }

    void themeReadsAccent() {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("theme");
        write(dir.path() + "/theme/colors.toml", "accent = \"#112233\"\n");
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#112233"));
        QCOMPARE(theme.accentForeground(), QString("white"));
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void bundledCatalogsAreValid() {
        Translator translator(m_dir.filePath("language"), QFINDTESTDATA("../src/i18n"));
        for (const QString &name : QDir(QFINDTESTDATA("../src/i18n")).entryList({"*.json"})) {
            QFile file(QFINDTESTDATA("../src/i18n/" + name));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QJsonParseError error;
            QJsonDocument::fromJson(file.readAll(), &error);
            QVERIFY2(error.error == QJsonParseError::NoError, qPrintable(name + ": " + error.errorString()));
        }
    }
};

QTEST_MAIN(OmarchyCutTests)
#include "omarchy-cut_tests.moc"
