/*
    SPDX-FileCopyrightText: 2026 Kdenlive-Claude contributors
    SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
*/

#pragma once

class McpServer;

namespace KdenliveMcpTools {
/** @brief Register all Kdenlive editing tools on the MCP server */
void registerAll(McpServer *server);
} // namespace KdenliveMcpTools
