/*
    SPDX-FileCopyrightText: 2026 Kdenlive-Claude contributors
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <functional>

class QTcpServer;
class QTcpSocket;

/** @brief Minimal Model Context Protocol server (Streamable HTTP transport, JSON responses only).
 *
 * Listens on 127.0.0.1 only. All tool handlers run on the GUI thread, so they can
 * safely call into Kdenlive's models. A handler replies through the given callback,
 * which allows asynchronous work (e.g. waiting for a clip to load).
 */
class McpServer : public QObject
{
    Q_OBJECT
public:
    using Reply = std::function<void(const QJsonObject &result, bool isError)>;
    using Handler = std::function<void(const QJsonObject &arguments, const Reply &reply)>;

    explicit McpServer(QObject *parent = nullptr);
    ~McpServer() override;

    /** @brief Register a tool. @param inputSchema JSON schema of the arguments object */
    void addTool(const QString &name, const QString &description, const QJsonObject &inputSchema, const Handler &handler);

    bool listen(quint16 port);
    quint16 port() const;

Q_SIGNALS:
    /** @brief Emitted when a tool is called, for UI feedback */
    void toolCalled(const QString &name);

private:
    struct Tool
    {
        QString description;
        QJsonObject schema;
        Handler handler;
    };
    QTcpServer *m_server;
    QHash<QString, Tool> m_tools;
    QStringList m_toolOrder;

    void onNewConnection();
    void processSocket(QTcpSocket *socket);
    void handleRpc(QTcpSocket *socket, const QByteArray &body);
    void sendHttp(QTcpSocket *socket, int status, const QByteArray &body, const QByteArray &contentType = QByteArrayLiteral("application/json"));
};
