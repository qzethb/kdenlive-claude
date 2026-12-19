/*
    SPDX-FileCopyrightText: 2026 Kdenlive-Claude contributors
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "kdenlivemcptools.h"
#include "mcpserver.h"

#include "bin/clipcreator.hpp"
#include "bin/projectclip.h"
#include "bin/projectfolder.h"
#include "bin/projectitemmodel.h"
#include "core.h"
#include "doc/docundostack.hpp"
#include "doc/kdenlivedoc.h"
#include "effects/effectsrepository.hpp"
#include "mainwindow.h"
#include "monitor/monitor.h"
#include "profiles/profilemodel.hpp"
#include "project/projectmanager.h"
#include "timeline2/model/timelinefunctions.hpp"
#include "timeline2/model/timelineitemmodel.hpp"
#include "timeline2/view/timelinewidget.h"

#include <QColor>
#include <QDomDocument>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <memory>

namespace {

using Reply = McpServer::Reply;

// ---------- small JSON helpers ----------

QJsonObject prop(const QString &type, const QString &description)
{
    return QJsonObject{{QStringLiteral("type"), type}, {QStringLiteral("description"), description}};
}

QJsonObject schema(const QJsonObject &properties = {}, const QStringList &required = {})
{
    QJsonObject s{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), properties}};
    if (!required.isEmpty()) {
        s.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    }
    return s;
}

QJsonObject ok(const QJsonObject &extra = {})
{
    QJsonObject o = extra;
    o.insert(QStringLiteral("ok"), true);
    return o;
}

void fail(const Reply &reply, const QString &message)
{
    reply(QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}}, true);
}

// ---------- Kdenlive accessors ----------

std::shared_ptr<TimelineItemModel> timeline()
{
    if (!pCore || !pCore->currentDoc() || !pCore->window()) {
        return nullptr;
    }
    TimelineWidget *w = pCore->window()->getCurrentTimeline();
    return w ? w->model() : nullptr;
}

QString clipTypeName(ClipType::ProducerType t)
{
    switch (t) {
    case ClipType::Audio: return QStringLiteral("audio");
    case ClipType::Video: return QStringLiteral("video");
    case ClipType::AV: return QStringLiteral("audio+video");
    case ClipType::Color: return QStringLiteral("color");
    case ClipType::Image: return QStringLiteral("image");
    case ClipType::Text:
    case ClipType::TextTemplate:
    case ClipType::QText: return QStringLiteral("title");
    case ClipType::SlideShow: return QStringLiteral("slideshow");
    case ClipType::Playlist: return QStringLiteral("playlist");
    case ClipType::Timeline: return QStringLiteral("sequence");
    case ClipType::Animation: return QStringLiteral("animation");
    default: return QStringLiteral("other");
    }
}

QJsonObject binClipInfo(const QString &binId)
{
    std::shared_ptr<ProjectClip> clip = pCore->projectItemModel()->getClipByBinID(binId);
    if (!clip) {
        return {};
    }
    const bool ready = clip->statusReady();
    QJsonObject o{{QStringLiteral("bin_id"), binId},
                  {QStringLiteral("name"), clip->clipName()},
                  {QStringLiteral("type"), clipTypeName(clip->clipType())},
                  {QStringLiteral("ready"), ready},
                  {QStringLiteral("path"), clip->url()}};
    if (ready) {
        o.insert(QStringLiteral("duration_frames"), static_cast<qint64>(clip->frameDuration()));
        o.insert(QStringLiteral("has_audio"), clip->hasAudio());
        o.insert(QStringLiteral("has_video"), clip->hasVideo());
    }
    return o;
}

QJsonObject timelineClipInfo(const std::shared_ptr<TimelineItemModel> &tl, int cid)
{
    return QJsonObject{{QStringLiteral("clip_id"), cid},
                       {QStringLiteral("bin_id"), tl->getClipBinId(cid)},
                       {QStringLiteral("track_id"), tl->getClipTrackId(cid)},
                       {QStringLiteral("position"), tl->getClipPosition(cid)},
                       {QStringLiteral("duration"), tl->getClipPlaytime(cid)},
                       {QStringLiteral("source_in"), tl->getClipIn(cid)}};
}

/** @brief Call @p done once all given bin clips are loaded, or after a timeout */
void whenReady(const QStringList &binIds, int timeoutMs, const std::function<void(bool)> &done)
{
    auto timer = new QTimer();
    auto elapsed = std::make_shared<QElapsedTimer>();
    elapsed->start();
    timer->setInterval(200);
    QObject::connect(timer, &QTimer::timeout, [timer, elapsed, binIds, timeoutMs, done]() {
        bool all = true;
        for (const QString &id : binIds) {
            auto clip = pCore->projectItemModel()->getClipByBinID(id);
            if (!clip || !clip->statusReady()) {
                all = false;
                break;
            }
        }
        if (all || elapsed->elapsed() > timeoutMs) {
            timer->stop();
            timer->deleteLater();
            done(all);
        }
    });
    timer->start();
}

QString colorString(const QString &input, const QString &fallback)
{
    QColor c(input);
    if (!c.isValid()) {
        c = QColor(fallback);
    }
    return QStringLiteral("%1,%2,%3,%4").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
}

/** @brief Build a simple Kdenlive title (single centered text block) */
QString buildTitleXml(const QString &text, int duration, int fontSize, const QString &color, const QString &placement, const QString &fontFamily)
{
    const int width = pCore->getCurrentProfile()->width();
    const int height = pCore->getCurrentProfile()->height();
    QFont font(fontFamily);
    font.setPixelSize(fontSize);
    font.setBold(true);
    const QFontMetricsF fm(font);
    QRectF box;
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        box.setWidth(qMax(box.width(), fm.horizontalAdvance(line)));
    }
    box.setHeight(fm.lineSpacing() * (text.count(QLatin1Char('\n')) + 1));
    const double x = (width - box.width()) / 2.;
    double y = (height - box.height()) / 2.;
    if (placement == QLatin1String("top")) {
        y = height * 0.08;
    } else if (placement == QLatin1String("bottom")) {
        y = height * 0.92 - box.height();
    } else if (placement == QLatin1String("lower_third")) {
        y = height * 0.72;
    }

    QDomDocument doc;
    QDomElement root = doc.createElement(QStringLiteral("kdenlivetitle"));
    root.setAttribute(QStringLiteral("width"), width);
    root.setAttribute(QStringLiteral("height"), height);
    root.setAttribute(QStringLiteral("duration"), duration);
    root.setAttribute(QStringLiteral("out"), duration - 1);
    root.setAttribute(QStringLiteral("LC_NUMERIC"), QStringLiteral("C"));
    doc.appendChild(root);

    QDomElement item = doc.createElement(QStringLiteral("item"));
    item.setAttribute(QStringLiteral("type"), QStringLiteral("QGraphicsTextItem"));
    item.setAttribute(QStringLiteral("z-index"), 0);
    QDomElement position = doc.createElement(QStringLiteral("position"));
    position.setAttribute(QStringLiteral("x"), QString::number(x, 'f', 2));
    position.setAttribute(QStringLiteral("y"), QString::number(y, 'f', 2));
    QDomElement transform = doc.createElement(QStringLiteral("transform"));
    transform.setAttribute(QStringLiteral("zoom"), 100);
    transform.appendChild(doc.createTextNode(QStringLiteral("1,0,0,0,1,0,0,0,1")));
    position.appendChild(transform);
    item.appendChild(position);

    QDomElement content = doc.createElement(QStringLiteral("content"));
    content.setAttribute(QStringLiteral("font"), font.family());
    content.setAttribute(QStringLiteral("font-weight"), 700);
    content.setAttribute(QStringLiteral("font-pixel-size"), fontSize);
    content.setAttribute(QStringLiteral("font-italic"), 0);
    content.setAttribute(QStringLiteral("font-underline"), 0);
    content.setAttribute(QStringLiteral("letter-spacing"), 0);
    content.setAttribute(QStringLiteral("font-color"), colorString(color, QStringLiteral("white")));
    content.setAttribute(QStringLiteral("font-outline"), qMax(1, fontSize / 25));
    content.setAttribute(QStringLiteral("font-outline-color"), QStringLiteral("0,0,0,255"));
    content.setAttribute(QStringLiteral("shadow"), QStringLiteral("0;#64000000;3;3;3"));
    content.setAttribute(QStringLiteral("typewriter"), QStringLiteral("0;2;1;0;0"));
    content.setAttribute(QStringLiteral("alignment"), static_cast<int>(Qt::AlignHCenter));
    content.setAttribute(QStringLiteral("box-width"), QString::number(box.width(), 'f', 2));
    content.setAttribute(QStringLiteral("box-height"), QString::number(box.height(), 'f', 2));
    content.setAttribute(QStringLiteral("tab-width"), 80);
    content.appendChild(doc.createTextNode(text));
    item.appendChild(content);
    root.appendChild(item);

    QDomElement start = doc.createElement(QStringLiteral("startviewport"));
    start.setAttribute(QStringLiteral("rect"), QStringLiteral("0,0,%1,%2").arg(width).arg(height));
    root.appendChild(start);
    QDomElement end = doc.createElement(QStringLiteral("endviewport"));
    end.setAttribute(QStringLiteral("rect"), QStringLiteral("0,0,%1,%2").arg(width).arg(height));
    root.appendChild(end);
    QDomElement background = doc.createElement(QStringLiteral("background"));
    background.setAttribute(QStringLiteral("color"), QStringLiteral("0,0,0,0"));
    root.appendChild(background);
    return doc.toString();
}

/** @brief Insert a bin clip on the timeline, optionally using a source in/out range */
void insertOnTimeline(const std::shared_ptr<TimelineItemModel> &tl, const QString &binId, int trackId, int position, int in, int out, const Reply &reply)
{
    QString id = binId;
    if (in >= 0 && out > in) {
        id = QStringLiteral("%1/%2/%3").arg(binId).arg(in).arg(out);
    }
    int cid = -1;
    if (!tl->requestClipInsertion(id, trackId, position, cid, true, true, false) || cid < 0) {
        fail(reply, QStringLiteral("Insertion failed (track locked, wrong track type for this clip, or space occupied?)"));
        return;
    }
    reply(ok(timelineClipInfo(tl, cid)), false);
}

// ---------- tools ----------

void getProjectState(const QJsonObject &, const Reply &reply)
{
    auto tl = timeline();
    if (!tl) {
        fail(reply, QStringLiteral("No project open"));
        return;
    }
    QJsonObject state;
    state.insert(QStringLiteral("project_file"), pCore->currentDoc()->url().toLocalFile());
    state.insert(QStringLiteral("fps"), pCore->getCurrentFps());
    state.insert(QStringLiteral("width"), pCore->getCurrentProfile()->width());
    state.insert(QStringLiteral("height"), pCore->getCurrentProfile()->height());
    state.insert(QStringLiteral("timeline_duration"), tl->duration());
    state.insert(QStringLiteral("playhead"), pCore->getMonitorPosition(Kdenlive::ProjectMonitor));

    QJsonArray bin;
    for (const QString &id : pCore->projectItemModel()->getAllClipIds()) {
        const QJsonObject info = binClipInfo(id);
        if (!info.isEmpty()) {
            bin.append(info);
        }
    }
    state.insert(QStringLiteral("bin_clips"), bin);

    QList<int> trackIds = tl->getTracksIds(false) + tl->getTracksIds(true);
    std::sort(trackIds.begin(), trackIds.end(), [&tl](int a, int b) { return tl->getTrackPosition(a) > tl->getTrackPosition(b); });
    QJsonArray tracks;
    for (int tid : std::as_const(trackIds)) {
        const auto items = tl->getItemsInRange(tid, 0, -1, false);
        std::vector<int> clips;
        for (int item : items) {
            if (tl->isClip(item)) {
                clips.push_back(item);
            }
        }
        std::sort(clips.begin(), clips.end(), [&tl](int a, int b) { return tl->getClipPosition(a) < tl->getClipPosition(b); });
        QJsonArray clipArray;
        for (int cid : clips) {
            clipArray.append(timelineClipInfo(tl, cid));
        }
        tracks.append(QJsonObject{{QStringLiteral("track_id"), tid},
                                  {QStringLiteral("name"), tl->getTrackFullName(tid)},
                                  {QStringLiteral("kind"), tl->isAudioTrack(tid) ? QStringLiteral("audio") : QStringLiteral("video")},
                                  {QStringLiteral("clips"), clipArray}});
    }
    state.insert(QStringLiteral("tracks"), tracks);
    state.insert(QStringLiteral("note"), QStringLiteral("All positions/durations are in frames. Tracks are listed top to bottom; upper video tracks "
                                                        "cover lower ones."));
    reply(state, false);
}

void importMedia(const QJsonObject &args, const Reply &reply)
{
    if (!timeline()) {
        fail(reply, QStringLiteral("No project open"));
        return;
    }
    const QJsonArray paths = args.value(QStringLiteral("paths")).toArray();
    if (paths.isEmpty()) {
        fail(reply, QStringLiteral("'paths' must be a non-empty array of file paths"));
        return;
    }
    auto model = pCore->projectItemModel();
    const QString root = model->getRootFolder()->clipId();
    QStringList ids;
    QJsonArray errors;
    Fun undo = []() { return true; };
    Fun redo = []() { return true; };
    for (const QJsonValue &v : paths) {
        const QString path = QFileInfo(v.toString()).absoluteFilePath();
        if (!QFileInfo::exists(path)) {
            errors.append(QStringLiteral("File not found: %1").arg(path));
            continue;
        }
        const QStringList existing = model->getClipByUrl(QFileInfo(path));
        if (!existing.isEmpty()) {
            ids << existing.constFirst();
            continue;
        }
        const QString id = ClipCreator::createClipFromFile(path, root, model, undo, redo);
        if (id == QLatin1String("-1") || id.isEmpty()) {
            errors.append(QStringLiteral("Could not import: %1").arg(path));
        } else {
            ids << id;
        }
    }
    pCore->pushUndo(undo, redo, QStringLiteral("Claude: import media"));
    whenReady(ids, 60000, [ids, errors, reply](bool) {
        QJsonArray clips;
        for (const QString &id : ids) {
            clips.append(binClipInfo(id));
        }
        reply(ok(QJsonObject{{QStringLiteral("clips"), clips}, {QStringLiteral("errors"), errors}}), clips.isEmpty());
    });
}

void insertClip(const QJsonObject &args, const Reply &reply)
{
    auto tl = timeline();
    if (!tl) {
        fail(reply, QStringLiteral("No project open"));
        return;
    }
    const QString binId = args.value(QStringLiteral("bin_id")).toVariant().toString();
    const int trackId = args.value(QStringLiteral("track_id")).toInt(-1);
    const int position = args.value(QStringLiteral("position")).toInt(0);
    const int in = args.value(QStringLiteral("source_in")).toInt(-1);
    const int out = args.value(QStringLiteral("source_out")).toInt(-1);
    if (!pCore->projectItemModel()->hasClip(binId)) {
        fail(reply, QStringLiteral("Unknown bin_id %1").arg(binId));
        return;
    }
    if (!tl->isTrack(trackId)) {
        fail(reply, QStringLiteral("Unknown track_id %1").arg(trackId));
        return;
    }
    whenReady({binId}, 30000, [tl, binId, trackId, position, in, out, reply](bool ready) {
        if (!ready) {
            fail(reply, QStringLiteral("Clip %1 is still loading, retry later").arg(binId));
            return;
        }
        insertOnTimeline(tl, binId, trackId, position, in, out, reply);
    });
}

void moveClip(const QJsonObject &args, const Reply &reply)
{
    auto tl = timeline();
    const int cid = args.value(QStringLiteral("clip_id")).toInt(-1);
    if (!tl || !tl->isClip(cid)) {
        fail(reply, QStringLiteral("Unknown clip_id"));
        return;
    }
    const int trackId = args.value(QStringLiteral("track_id")).toInt(tl->getClipTrackId(cid));
    const int position = args.value(QStringLiteral("position")).toInt(tl->getClipPosition(cid));
    if (!tl->requestClipMove(cid, trackId, position, true, true, true)) {
        fail(reply, QStringLiteral("Move refused (overlap with another clip, locked or incompatible track?)"));
        return;
    }
    reply(ok(timelineClipInfo(tl, cid)), false);
}

void cutClip(const QJsonObject &args, const Reply &reply)
{
    auto tl = timeline();
    const int cid = args.value(QStringLiteral("clip_id")).toInt(-1);
    const int position = args.value(QStringLiteral("position")).toInt(-1);
    if (!tl || !tl->isClip(cid)) {
        fail(reply, QStringLiteral("Unknown clip_id"));
        return;
    }
    const int start = tl->getClipPosition(cid);
    if (position <= start || position >= start + tl->getClipPlaytime(cid)) {
        fail(reply, QStringLiteral("position must be strictly inside the clip (timeline frames %1-%2)").arg(start).arg(start + tl->getClipPlaytime(cid)));
        return;
    }
    const int trackId = tl->getClipTrackId(cid);
    if (!TimelineFunctions::requestClipCut(tl, cid, position)) {
        fail(reply, QStringLiteral("Cut failed"));
        return;
    }
    QJsonArray parts;
    for (int item : tl->getItemsInRange(trackId, start, position + 1, false)) {
        if (tl->isClip(item)) {
            parts.append(timelineClipInfo(tl, item));
        }
    }
    reply(ok(QJsonObject{{QStringLiteral("clips_around_cut"), parts}}), false);
}

void resizeClip(const QJsonObject &args, const Reply &reply)
{
    auto tl = timeline();
    const int cid = args.value(QStringLiteral("clip_id")).toInt(-1);
    const int duration = args.value(QStringLiteral("duration")).toInt(-1);
    const bool fromStart = args.value(QStringLiteral("trim_start")).toBool(false);
    if (!tl || !tl->isClip(cid) || duration <= 0) {
        fail(reply, QStringLiteral("Need a valid clip_id and a positive duration"));
        return;
    }
    const int result = tl->requestItemResize(cid, duration, !fromStart, true);
    if (result < 0) {
        fail(reply, QStringLiteral("Resize refused (not enough source media or overlap?)"));
        return;
    }
    reply(ok(timelineClipInfo(tl, cid)), false);
}

void deleteClip(const QJsonObject &args, const Reply &reply)
{
    auto tl = timeline();
    const int cid = args.value(QStringLiteral("clip_id")).toInt(-1);
    if (!tl || !tl->isClip(cid)) {
        fail(reply, QStringLiteral("Unknown clip_id"));
        return;
    }
    if (!tl->requestItemDeletion(cid, true)) {
        fail(reply, QStringLiteral("Delete failed"));
        return;
    }
    reply(ok(), false);
}

void listEffects(const QJsonObject &args, const Reply &reply)
{
    const QString filter = args.value(QStringLiteral("filter")).toString();
    QJsonArray effects;
    for (const auto &pair : EffectsRepository::get()->getNames()) {
        if (filter.isEmpty() || pair.first.contains(filter, Qt::CaseInsensitive) || pair.second.contains(filter, Qt::CaseInsensitive)) {
            effects.append(QJsonObject{{QStringLiteral("effect_id"), pair.first}, {QStringLiteral("name"), pair.second}});
        }
    }
    reply(ok(QJsonObject{{QStringLiteral("effects"), effects}}), false);
}

void addEffect(const QJsonObject &args, const Reply &reply)
{
    auto tl = timeline();
    const int cid = args.value(QStringLiteral("clip_id")).toInt(-1);
    const QString effectId = args.value(QStringLiteral("effect_id")).toString();
    if (!tl || !tl->isClip(cid)) {
        fail(reply, QStringLiteral("Unknown clip_id"));
        return;
    }
    if (!EffectsRepository::get()->exists(effectId)) {
        fail(reply, QStringLiteral("Unknown effect_id, use list_effects"));
        return;
    }
    const QVariantList res = tl->addClipEffect(cid, effectId);
    if (res.isEmpty()) {
        fail(reply, QStringLiteral("Effect could not be added to this clip"));
        return;
    }
    reply(ok(QJsonObject{{QStringLiteral("clip_id"), cid}, {QStringLiteral("effect_id"), effectId}}), false);
}

void addTitle(const QJsonObject &args, const Reply &reply)
{
    auto tl = timeline();
    if (!tl) {
        fail(reply, QStringLiteral("No project open"));
        return;
    }
    const QString text = args.value(QStringLiteral("text")).toString();
    if (text.trimmed().isEmpty()) {
        fail(reply, QStringLiteral("'text' is required"));
        return;
    }
    const int duration = qMax(1, args.value(QStringLiteral("duration")).toInt(qRound(pCore->getCurrentFps() * 5)));
    const int fontSize = args.value(QStringLiteral("font_size")).toInt(qMax(24, pCore->getCurrentProfile()->height() / 12));
    const QString color = args.value(QStringLiteral("color")).toString(QStringLiteral("white"));
    const QString placement = args.value(QStringLiteral("placement")).toString(QStringLiteral("center"));
    const QString family = args.value(QStringLiteral("font")).toString(QStringLiteral("Sans Serif"));
    const int trackId = args.value(QStringLiteral("track_id")).toInt(-1);
    const int position = args.value(QStringLiteral("position")).toInt(-1);

    std::unordered_map<QString, QString> properties;
    properties[QStringLiteral("xmldata")] = buildTitleXml(text, duration, fontSize, color, placement, family);
    auto model = pCore->projectItemModel();
    const QString name = text.section(QLatin1Char('\n'), 0, 0).left(40);
    const QString binId = ClipCreator::createTitleClip(properties, duration, name, model->getRootFolder()->clipId(), model);
    if (binId.isEmpty() || binId == QLatin1String("-1")) {
        fail(reply, QStringLiteral("Title creation failed"));
        return;
    }
    if (trackId < 0 || position < 0) {
        reply(ok(QJsonObject{{QStringLiteral("bin_id"), binId}, {QStringLiteral("note"), QStringLiteral("Title added to bin; use insert_clip to place it")}}),
              false);
        return;
    }
    if (!tl->isTrack(trackId) || tl->isAudioTrack(trackId)) {
        fail(reply, QStringLiteral("Title created in bin (bin_id %1) but track_id must be a video track").arg(binId));
        return;
    }
    whenReady({binId}, 15000, [tl, binId, trackId, position, reply](bool) { insertOnTimeline(tl, binId, trackId, position, -1, -1, reply); });
}

void addTrack(const QJsonObject &args, const Reply &reply)
{
    auto tl = timeline();
    if (!tl) {
        fail(reply, QStringLiteral("No project open"));
        return;
    }
    const bool audio = args.value(QStringLiteral("kind")).toString() == QLatin1String("audio");
    const QString name = args.value(QStringLiteral("name")).toString();
    int tid = -1;
    if (!tl->requestTrackInsertion(-1, tid, name, audio) || tid < 0) {
        fail(reply, QStringLiteral("Track creation failed"));
        return;
    }
    reply(ok(QJsonObject{{QStringLiteral("track_id"), tid}}), false);
}

void seek(const QJsonObject &args, const Reply &reply)
{
    if (!timeline()) {
        fail(reply, QStringLiteral("No project open"));
        return;
    }
    const int position = qMax(0, args.value(QStringLiteral("position")).toInt(0));
    pCore->seekMonitor(Kdenlive::ProjectMonitor, position);
    reply(ok(QJsonObject{{QStringLiteral("playhead"), position}}), false);
}

void playback(const QJsonObject &args, const Reply &reply)
{
    Monitor *monitor = pCore->getMonitor(Kdenlive::ProjectMonitor);
    if (!monitor) {
        fail(reply, QStringLiteral("Project monitor unavailable"));
        return;
    }
    const bool play = args.value(QStringLiteral("play")).toBool(true);
    monitor->switchPlay(play);
    reply(ok(QJsonObject{{QStringLiteral("playing"), play}}), false);
}

void undoRedo(bool undo, const Reply &reply)
{
    auto stack = pCore->undoStack();
    if (!stack) {
        fail(reply, QStringLiteral("No undo stack"));
        return;
    }
    if (undo ? !stack->canUndo() : !stack->canRedo()) {
        fail(reply, undo ? QStringLiteral("Nothing to undo") : QStringLiteral("Nothing to redo"));
        return;
    }
    const QString text = undo ? stack->undoText() : stack->redoText();
    undo ? stack->undo() : stack->redo();
    reply(ok(QJsonObject{{QStringLiteral("action"), text}}), false);
}

void saveProject(const QJsonObject &, const Reply &reply)
{
    if (!pCore->currentDoc()) {
        fail(reply, QStringLiteral("No project open"));
        return;
    }
    if (pCore->currentDoc()->url().isEmpty()) {
        fail(reply, QStringLiteral("Project has never been saved: ask the user to save it once with File > Save As"));
        return;
    }
    if (!pCore->projectManager()->saveFile()) {
        fail(reply, QStringLiteral("Save failed"));
        return;
    }
    reply(ok(QJsonObject{{QStringLiteral("project_file"), pCore->currentDoc()->url().toLocalFile()}}), false);
}

} // namespace

void KdenliveMcpTools::registerAll(McpServer *s)
{
    const QString integer = QStringLiteral("integer");
    const QString str = QStringLiteral("string");

    s->addTool(QStringLiteral("get_project_state"),
               QStringLiteral("Describe the open project: fps, resolution, playhead, bin clips (bin_id, duration, type) and every track with its "
                              "timeline clips (clip_id, position, duration, source_in). Call this first and after edits to check the result."),
               schema(), getProjectState);
    s->addTool(QStringLiteral("import_media"),
               QStringLiteral("Import media files (video, audio, images) into the project bin. Waits until they are loaded and returns their bin_id."),
               schema({{QStringLiteral("paths"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                                                             {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), str}}},
                                                             {QStringLiteral("description"), QStringLiteral("Absolute file paths")}}}},
                      {QStringLiteral("paths")}),
               importMedia);
    s->addTool(QStringLiteral("insert_clip"),
               QStringLiteral("Place a bin clip on a timeline track at a frame position. Optionally use only part of the source with source_in/source_out "
                              "(frames in the source clip). Audio+video clips put on a video track also get their audio on the matching audio track."),
               schema({{QStringLiteral("bin_id"), prop(str, QStringLiteral("Bin clip id from get_project_state"))},
                       {QStringLiteral("track_id"), prop(integer, QStringLiteral("Target track id"))},
                       {QStringLiteral("position"), prop(integer, QStringLiteral("Timeline position in frames"))},
                       {QStringLiteral("source_in"), prop(integer, QStringLiteral("Optional first source frame"))},
                       {QStringLiteral("source_out"), prop(integer, QStringLiteral("Optional last source frame"))}},
                      {QStringLiteral("bin_id"), QStringLiteral("track_id"), QStringLiteral("position")}),
               insertClip);
    s->addTool(QStringLiteral("move_clip"), QStringLiteral("Move a timeline clip to another position and/or track."),
               schema({{QStringLiteral("clip_id"), prop(integer, QStringLiteral("Timeline clip id"))},
                       {QStringLiteral("track_id"), prop(integer, QStringLiteral("Destination track (default: same)"))},
                       {QStringLiteral("position"), prop(integer, QStringLiteral("Destination position in frames (default: same)"))}},
                      {QStringLiteral("clip_id")}),
               moveClip);
    s->addTool(QStringLiteral("cut_clip"), QStringLiteral("Split a timeline clip in two at a timeline frame position (like the razor tool)."),
               schema({{QStringLiteral("clip_id"), prop(integer, QStringLiteral("Timeline clip id"))},
                       {QStringLiteral("position"), prop(integer, QStringLiteral("Timeline frame where to cut, strictly inside the clip"))}},
                      {QStringLiteral("clip_id"), QStringLiteral("position")}),
               cutClip);
    s->addTool(QStringLiteral("resize_clip"),
               QStringLiteral("Change the duration of a timeline clip by trimming its end (default) or its start (trim_start=true)."),
               schema({{QStringLiteral("clip_id"), prop(integer, QStringLiteral("Timeline clip id"))},
                       {QStringLiteral("duration"), prop(integer, QStringLiteral("New duration in frames"))},
                       {QStringLiteral("trim_start"), prop(QStringLiteral("boolean"), QStringLiteral("Trim the start instead of the end"))}},
                      {QStringLiteral("clip_id"), QStringLiteral("duration")}),
               resizeClip);
    s->addTool(QStringLiteral("delete_clip"), QStringLiteral("Remove a clip from the timeline (it stays in the bin)."),
               schema({{QStringLiteral("clip_id"), prop(integer, QStringLiteral("Timeline clip id"))}}, {QStringLiteral("clip_id")}), deleteClip);
    s->addTool(QStringLiteral("list_effects"), QStringLiteral("List available effects (effect_id and name), optionally filtered by a search word."),
               schema({{QStringLiteral("filter"), prop(str, QStringLiteral("Optional search text, e.g. 'blur', 'fade', 'volume'"))}}), listEffects);
    s->addTool(QStringLiteral("add_effect"), QStringLiteral("Add an effect to a timeline clip, with default parameters (e.g. fadein, fadeout, blur)."),
               schema({{QStringLiteral("clip_id"), prop(integer, QStringLiteral("Timeline clip id"))},
                       {QStringLiteral("effect_id"), prop(str, QStringLiteral("Effect id from list_effects"))}},
                      {QStringLiteral("clip_id"), QStringLiteral("effect_id")}),
               addEffect);
    s->addTool(QStringLiteral("add_title"),
               QStringLiteral("Create a text title clip. If track_id and position are given, also place it on that video track (put it on a track "
                              "above the footage to overlay it)."),
               schema({{QStringLiteral("text"), prop(str, QStringLiteral("Title text, may contain line breaks"))},
                       {QStringLiteral("duration"), prop(integer, QStringLiteral("Duration in frames (default 5 seconds)"))},
                       {QStringLiteral("placement"), prop(str, QStringLiteral("center (default), top, bottom or lower_third"))},
                       {QStringLiteral("font_size"), prop(integer, QStringLiteral("Font size in pixels"))},
                       {QStringLiteral("color"), prop(str, QStringLiteral("Text color name or #RRGGBB (default white)"))},
                       {QStringLiteral("font"), prop(str, QStringLiteral("Font family"))},
                       {QStringLiteral("track_id"), prop(integer, QStringLiteral("Optional video track to place it on"))},
                       {QStringLiteral("position"), prop(integer, QStringLiteral("Optional timeline position in frames"))}},
                      {QStringLiteral("text")}),
               addTitle);
    s->addTool(QStringLiteral("add_track"), QStringLiteral("Add a new video or audio track."),
               schema({{QStringLiteral("kind"), prop(str, QStringLiteral("video or audio"))}, {QStringLiteral("name"), prop(str, QStringLiteral("Optional name"))}},
                      {QStringLiteral("kind")}),
               addTrack);
    s->addTool(QStringLiteral("seek"), QStringLiteral("Move the timeline playhead to a frame so the user sees that moment in the monitor."),
               schema({{QStringLiteral("position"), prop(integer, QStringLiteral("Frame"))}}, {QStringLiteral("position")}), seek);
    s->addTool(QStringLiteral("playback"), QStringLiteral("Start (play=true) or pause (play=false) playback in the project monitor."),
               schema({{QStringLiteral("play"), prop(QStringLiteral("boolean"), QStringLiteral("true to play, false to pause"))}}), playback);
    s->addTool(QStringLiteral("undo"), QStringLiteral("Undo the last action."), schema(), [](const QJsonObject &, const Reply &r) { undoRedo(true, r); });
    s->addTool(QStringLiteral("redo"), QStringLiteral("Redo the last undone action."), schema(), [](const QJsonObject &, const Reply &r) { undoRedo(false, r); });
    s->addTool(QStringLiteral("save_project"), QStringLiteral("Save the project file."), schema(), saveProject);
}
