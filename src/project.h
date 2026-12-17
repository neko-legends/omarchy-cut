#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <functional>
#include <memory>

#include <Mlt.h>

// The timeline document: an MLT tractor with one playlist per track, laid out
// the way Shotcut lays it out (a black "background" track at index 0, then
// audio and video tracks with shotcut:name, shotcut:audio and shotcut:video),
// so projects open in Shotcut and melt and come back unchanged. Edits work on
// the tractor in place; undo keeps MLT XML snapshots, which is the format the
// project is saved in anyway and carries every filter and property along.
class Project : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString path READ path NOTIFY pathChanged)
    Q_PROPERTY(QString title READ title NOTIFY pathChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY dirtyChanged)
    Q_PROPERTY(bool hasTimeline READ hasTimeline NOTIFY timelineChanged)
    Q_PROPERTY(int length READ length NOTIFY timelineChanged)
    Q_PROPERTY(QVariantList tracks READ tracks NOTIFY timelineChanged)
    Q_PROPERTY(QVariantList editPoints READ editPoints NOTIFY timelineChanged)
    Q_PROPERTY(double fps READ fps NOTIFY profileChanged)
    Q_PROPERTY(int width READ width NOTIFY profileChanged)
    Q_PROPERTY(int height READ height NOTIFY profileChanged)
    Q_PROPERTY(double displayAspect READ displayAspect NOTIFY profileChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyChanged)

public:
    explicit Project(QObject *parent = nullptr);
    ~Project() override;

    // Loads MLT's plugins once per process, quietly.
    static void initializeMlt();

    QString path() const { return m_path; }
    QString title() const;
    bool dirty() const { return m_dirty; }
    bool hasTimeline() const { return m_tractor != nullptr; }
    int length() const;
    QVariantList tracks() const;
    QVariantList editPoints() const;
    double fps() const;
    int width() const;
    int height() const;
    double displayAspect() const;
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    QString lastError() const { return m_error; }

    Mlt::Profile &profile() { return *m_profile; }
    Mlt::Tractor *tractor() const { return m_tractor.get(); }

    // Every media file the timeline reads, so exports never overwrite one.
    QStringList mediaPaths() const;

    // A .mlt file opens as the project; any other file starts a new project
    // shaped to that media, the way Shotcut's automatic video mode does.
    Q_INVOKABLE bool open(const QString &path);
    // Appends the file to the end of a track, starting a project if needed.
    // track -1 picks the first track of the right kind, adding one if missing.
    Q_INVOKABLE bool addMedia(const QString &path, int track = -1);
    // Places the file at a frame on a track, over whatever is there (a drop
    // onto the timeline).
    Q_INVOKABLE bool addMediaAt(const QString &path, int track, int position);
    // Puts the file on a new track of its kind, at a frame (a drop onto the
    // preview). Returns the new track, or -1.
    Q_INVOKABLE int addMediaOnNewTrack(const QString &path, int position);
    Q_INVOKABLE bool save();
    Q_INVOKABLE bool saveAs(const QString &path);
    Q_INVOKABLE void close();

    // Edits; each is one undo step and returns false when there was nothing to do.
    Q_INVOKABLE bool split(int track, int position);
    Q_INVOKABLE bool splitAll(int position);
    Q_INVOKABLE bool lift(int track, int clip);
    Q_INVOKABLE bool rippleDelete(int track, int clip);
    Q_INVOKABLE bool moveClip(int track, int clip, int toTrack, int toPosition);
    Q_INVOKABLE bool trimIn(int track, int clip, int delta);
    Q_INVOKABLE bool trimOut(int track, int clip, int delta);
    Q_INVOKABLE int addTrack(bool audio);
    // Removes the track, its clips, and the transitions that mix it in.
    Q_INVOKABLE bool removeTrack(int track);
    // Moves a track to where another of the same kind is, shifting those in
    // between; for video, higher tracks draw on top.
    Q_INVOKABLE bool moveTrack(int track, int toTrack);
    Q_INVOKABLE bool toggleHidden(int track);
    Q_INVOKABLE bool toggleMuted(int track);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();

    // A clip's settings for the properties panel: name, file, speed, gain,
    // fades, and size/position/rotation, read from the same filters and
    // producers Shotcut uses.
    Q_INVOKABLE QVariantMap clipProperties(int track, int clip) const;
    // Speed through a timewarp producer, as Shotcut's clip properties do.
    Q_INVOKABLE bool setClipSpeed(int track, int clip, double speed, bool keepPitch);
    // Gain in dB through Shotcut's "Gain / Volume" filter; 0 removes it.
    Q_INVOKABLE bool setClipGain(int track, int clip, double decibels);
    // kind is videoIn, videoOut, audioIn or audioOut; 0 frames removes the fade.
    Q_INVOKABLE bool setClipFade(int track, int clip, const QString &kind, int frames);
    // Shotcut's "Size, Position & Rotate" (affine) filter, in project pixels.
    Q_INVOKABLE bool setClipTransform(int track, int clip, double x, double y, double width, double height,
                                      double rotation);
    Q_INVOKABLE bool clearClipTransform(int track, int clip);

    // Changes the project canvas resolution (even pixels, 16..16384) as one undo step.
    Q_INVOKABLE bool setResolution(int width, int height);
    // Dragging a value: changes show in the preview as they happen, and the
    // whole drag becomes one undo step when it ends.
    Q_INVOKABLE void beginLiveEdit();
    Q_INVOKABLE bool liveClipTransform(int track, int clip, double x, double y, double width, double height,
                                       double rotation);
    Q_INVOKABLE void endLiveEdit();

    // The clip index on the track covering the frame, or -1 for blank space.
    Q_INVOKABLE int clipAt(int track, int position) const;
    Q_INVOKABLE QString timecode(int frames) const;

    // MLT XML of the whole project. Paths are written relative to root, like
    // Shotcut, when root is given.
    QString toXml(const QString &root = {}) const;
    bool loadXml(const QString &xml, const QString &root);

signals:
    void pathChanged();
    void dirtyChanged();
    void timelineChanged();
    void profileChanged();
    void historyChanged();
    // The player must let go of the tractor before it is replaced, and pick up
    // the new one after.
    void aboutToReplaceTractor();
    void tractorReplaced();
    void errorOccurred(const QString &message);
    // The picture changed but the timeline did not (a live drag).
    void previewChanged();

private:
    bool fail(const QString &message);
    bool edit(const std::function<bool()> &operation);
    void setTractor(std::unique_ptr<Mlt::Producer> root, std::unique_ptr<Mlt::Tractor> tractor);
    bool adoptRoot(std::unique_ptr<Mlt::Producer> root);
    void newTimeline();
    std::unique_ptr<Mlt::Playlist> playlist(int track) const;
    bool isBackground(int track) const;
    bool isAudioTrack(int track) const;
    int addTrackNow(bool audio);
    void plantTransitions(int track, bool audio);
    QList<int> tracksOfKind(bool audio) const;
    // Stacks the video tracks bottom to top: one blend per video track onto
    // the background, applied in track order, none disabled.
    void normalizeVideoBlends();
    void adjustBackground();
    std::unique_ptr<Mlt::Producer> createMedia(const QString &path);
    static bool isAudioOnly(Mlt::Producer &producer);
    void copyFilters(Mlt::Producer &from, Mlt::Producer &to);
    std::unique_ptr<Mlt::Producer> clipCut(int track, int clip) const;
    // The clip's filter Shotcut knows by this name, on the cut or its media.
    std::unique_ptr<Mlt::Filter> findFilter(Mlt::Producer &cut, const char *name) const;
    void removeFilter(Mlt::Producer &cut, const char *name, bool includeMedia = true);
    int fadeFrames(Mlt::Producer &cut, const char *name, bool in) const;
    // Splits a clip, giving each half the filters, with the fade-out kept on
    // the right half and the fade-in on the left.
    void splitClip(Mlt::Playlist &list, int clip, int position);
    std::unique_ptr<Mlt::Filter> ensureFilter(Mlt::Producer &cut, const char *name, const char *service);
    // Re-fits every filter to the clip's in and out, and rebuilds fades, after
    // the clip's length changes.
    void retimeFilters(Mlt::Producer &cut);
    void writeFade(Mlt::Filter &filter, const QString &kind, int frames, int length);
    bool applyTransform(Mlt::Producer &cut, double x, double y, double width, double height, double rotation);
    void setPath(const QString &path);
    void setDirty(bool dirty);
    QString root() const;

    std::unique_ptr<Mlt::Profile> m_profile;
    std::unique_ptr<Mlt::Producer> m_root;
    std::unique_ptr<Mlt::Tractor> m_tractor;
    QString m_path;
    QString m_root_directory;
    bool m_dirty = false;
    QStringList m_undo, m_redo;
    QString m_error;
    QString m_liveBefore;
    bool m_liveChanged = false;
};

namespace Timeline {
// Pure playlist operations, kept apart so tests can drive them directly.
// Overwrites [position, position + length) with the producer, padding with
// blank space past the end.
void overwrite(Mlt::Playlist &playlist, int position, Mlt::Producer &producer);
// Splits whatever covers position so a clip boundary falls there.
void splitAt(Mlt::Playlist &playlist, int position);
// Grows or shrinks the blank at index by delta frames, removing it at zero.
void resizeBlank(Mlt::Playlist &playlist, int index, int delta);
}
