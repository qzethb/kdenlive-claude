# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
# Intégration Claude : serveur MCP local exposant les actions de montage.

set(kdenlive_SRCS
  ${kdenlive_SRCS}
  claude/mcpserver.cpp
  claude/kdenlivemcptools.cpp
  PARENT_SCOPE)
