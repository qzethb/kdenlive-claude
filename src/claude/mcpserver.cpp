/*
    SPDX-FileCopyrightText: 2026 Kdenlive-Claude contributors
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#include "mcpserver.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>

namespace {
constexpr int kMaxRequestSize = 8 * 1024 * 1024;
const char *kBufferProperty = "mcpBuffer";

QJsonObject rpcError(const QJsonValue &id, int code, const QString &message)
{
    return QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                       {QStringLiteral("id"), id},
                       {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}}};
}

QJsonObject rpcResult(const QJsonValue &id, const QJsonObject &result)
{
    return QJsonObject{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}};
}

bool originAllowed(const QByteArray &origin)
{
    if (origin.isEmpty()) {
        return true;
    }
    const QByteArray o = origin.toLower();
    return o.startsWith("http://127.0.0.1") || o.startsWith("http://localhost") || o.startsWith("http://[::1]");
}
} // namespace

McpServer::McpServer(QObject *parent)
    : QObject(parent)
    , m_server(new QTcpServer(this))
{
    connect(m_server, &QTcpServer::newConnection, this, &McpServer::onNewConnection);
}

McpServer::~McpServer() = default;

void McpServer::addTool(const QString &name, const QString &description, const QJsonObject &inputSchema, const Handler &handler)
{
    if (!m_tools.contains(name)) {
        m_toolOrder << name;
    }
    m_tools.insert(name, Tool{description, inputSchema, handler});
}

bool McpServer::listen(quint16 port)
{
    return m_server->listen(QHostAddress::LocalHost, port);
}

quint16 McpServer::port() const
{
    return m_server->serverPort();
}

void McpServer::onNewConnection()
{
    while (QTcpSocket *socket = m_server->nextPendingConnection()) {
        connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { processSocket(socket); });
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }
}

void McpServer::processSocket(QTcpSocket *socket)
{
    QByteArray buffer = socket->property(kBufferProperty).toByteArray() + socket->readAll();
    if (buffer.size() > kMaxRequestSize) {
        sendHttp(socket, 413, QByteArray());
        return;
    }
    const int headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        socket->setProperty(kBufferProperty, buffer);
        return;
    }
    const QList<QByteArray> lines = buffer.left(headerEnd).split('\n');
    const QList<QByteArray> requestLine = lines.value(0).trimmed().split(' ');
    const QByteArray method = requestLine.value(0);
    QByteArray path = requestLine.value(1);
    int contentLength = 0;
    QByteArray origin;
    for (int i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const int colon = line.indexOf(':');
        if (colon <= 0) {
            continue;
        }
        const QByteArray key = line.left(colon).trimmed().toLower();
        const QByteArray value = line.mid(colon + 1).trimmed();
        if (key == "content-length") {
            contentLength = value.toInt();
        } else if (key == "origin") {
            origin = value;
        }
    }
    if (buffer.size() < headerEnd + 4 + contentLength) {
        socket->setProperty(kBufferProperty, buffer);
        return;
    }
    const QByteArray body = buffer.mid(headerEnd + 4, contentLength);
    socket->setProperty(kBufferProperty, QByteArray());

    if (!originAllowed(origin)) {
        sendHttp(socket, 403, QByteArray());
        return;
    }
    if (const int q = path.indexOf('?'); q >= 0) {
        path.truncate(q);
    }
    if (path != "/mcp" && path != "/mcp/") {
        sendHttp(socket, 404, QByteArray());
        return;
    }
    if (method == "POST") {
        handleRpc(socket, body);
    } else if (method == "DELETE") {
        sendHttp(socket, 200, QByteArray());
    } else {
        // No server-initiated SSE stream
        sendHttp(socket, 405, QByteArray());
    }
}

void McpServer::handleRpc(QTcpSocket *socket, const QByteArray &body)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        sendHttp(socket, 400, QJsonDocument(rpcError(QJsonValue::Null, -32700, QStringLiteral("Parse error"))).toJson(QJsonDocument::Compact));
        return;
    }
    const QJsonObject req = doc.object();
    const QString method = req.value(QStringLiteral("method")).toString();
    const QJsonObject params = req.value(QStringLiteral("params")).toObject();
    if (!req.contains(QStringLiteral("id"))) {
        // Notification (e.g. notifications/initialized)
        sendHttp(socket, 202, QByteArray());
        return;
    }
    const QJsonValue id = req.value(QStringLiteral("id"));
    QPointer<QTcpSocket> guard(socket);
    auto respond = [this, guard](const QJsonObject &obj) {
        if (guard) {
            sendHttp(guard, 200, QJsonDocument(obj).toJson(QJsonDocument::Compact));
        }
    };

    if (method == QLatin1String("initialize")) {
        QString version = params.value(QStringLiteral("protocolVersion")).toString();
        if (version.isEmpty()) {
            version = QStringLiteral("2025-06-18");
        }
        respond(rpcResult(id, QJsonObject{{QStringLiteral("protocolVersion"), version},
                                          {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject{}}}},
                                          {QStringLiteral("serverInfo"),
                                           QJsonObject{{QStringLiteral("name"), QStringLiteral("kdenlive")}, {QStringLiteral("version"), QStringLiteral("0.1.0")}}},
                                          {QStringLiteral("instructions"),
                                           QStringLiteral("Tools to edit the video project currently open in Kdenlive, live. Times are in frames: "
                                                          "call get_project_state first to learn fps, tracks, bin clips and timeline clips.")}}));
    } else if (method == QLatin1String("ping")) {
        respond(rpcResult(id, QJsonObject{}));
    } else if (method == QLatin1String("tools/list")) {
        QJsonArray tools;
        for (const QString &name : std::as_const(m_toolOrder)) {
            const Tool &t = m_tools[name];
            tools.append(QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("description"), t.description}, {QStringLiteral("inputSchema"), t.schema}});
        }
        respond(rpcResult(id, QJsonObject{{QStringLiteral("tools"), tools}}));
    } else if (method == QLatin1String("tools/call")) {
        const QString name = params.value(QStringLiteral("name")).toString();
        if (!m_tools.contains(name)) {
            respond(rpcError(id, -32602, QStringLiteral("Unknown tool: %1").arg(name)));
            return;
        }
        Q_EMIT toolCalled(name);
        m_tools[name].handler(params.value(QStringLiteral("arguments")).toObject(), [respond, id](const QJsonObject &result, bool isError) {
            const QString text = QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Indented));
            respond(rpcResult(id, QJsonObject{{QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                                                                 {QStringLiteral("text"), text}}}},
                                              {QStringLiteral("isError"), isError}}));
        });
    } else {
        respond(rpcError(id, -32601, QStringLiteral("Method not found: %1").arg(method)));
    }
}

void McpServer::sendHttp(QTcpSocket *socket, int status, const QByteArray &body, const QByteArray &contentType)
{
    QByteArray reason;
    switch (status) {
    case 200: reason = "OK"; break;
    case 202: reason = "Accepted"; break;
    case 400: reason = "Bad Request"; break;
    case 403: reason = "Forbidden"; break;
    case 404: reason = "Not Found"; break;
    case 405: reason = "Method Not Allowed"; break;
    case 413: reason = "Payload Too Large"; break;
    default: reason = "Error"; break;
    }
    QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\n";
    if (!body.isEmpty()) {
        response += "Content-Type: " + contentType + "\r\n";
    }
    response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    if (status == 405) {
        response += "Allow: POST, DELETE\r\n";
    }
    response += "Connection: close\r\n\r\n" + body;
    socket->write(response);
    socket->disconnectFromHost();
}
