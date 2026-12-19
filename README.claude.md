# Kdenlive pilotable par Claude

Fork de [Kdenlive](https://kdenlive.org) 26.12.0 dans lequel Claude est intégré
pour faire le montage en direct dans le logiciel.

## Plan

1. **Fork + compilation Windows automatique** : GitHub Actions compile Kdenlive
   pour Windows à chaque push (onglet *Actions* → *Windows build* → artefact
   `kdenlive-claude-windows`). Dézipper, puis lancer `Lancer Kdenlive.bat`.
2. **Serveur MCP intégré** : Kdenlive expose ses actions (import, timeline,
   titres, effets, rendu) en MCP local, via la pile d'annulation (Ctrl+Z).
3. **Panneau « Claude »** : un dock dans Kdenlive qui lance Claude Code
   (connexion avec l'abonnement claude.ai, pas de clé API) et le relie au
   serveur MCP.
4. **Tests sur de vrais rushes** et ajustements.

## Code amont

Base : tag `v26.12.0` de https://invent.kde.org/multimedia/kdenlive
(miroir https://github.com/KDE/kdenlive). Licence GPL-3.0, comme Kdenlive.

## Piloter Kdenlive avec Claude Code (étape 2)

Au démarrage, Kdenlive ouvre un serveur MCP local sur
`http://127.0.0.1:41790/mcp` (accessible uniquement depuis ton PC ; port
modifiable avec la variable d'environnement `KDENLIVE_MCP_PORT`).

1. Installer Claude Code (PowerShell, sans droits administrateur) :
   ```powershell
   irm https://claude.ai/install.ps1 | iex
   ```
   Ouvrir un nouveau terminal, lancer `claude` et se connecter avec son
   compte claude.ai (Pro ou Max).
2. Déclarer Kdenlive auprès de Claude Code (une seule fois) :
   ```powershell
   claude mcp add --transport http --scope user kdenlive http://127.0.0.1:41790/mcp
   ```
3. Lancer Kdenlive, ouvrir ou créer un projet, puis dans un terminal :
   ```powershell
   claude
   ```
   et demander par exemple : « Importe les vidéos de C:\Rushes, monte les
   trois meilleurs plans à la suite avec un titre "Vacances 2026" au début ».
   Taper `/mcp` dans Claude Code pour vérifier que `kdenlive` est connecté.

Actions disponibles : `get_project_state`, `import_media`, `insert_clip`,
`move_clip`, `cut_clip`, `resize_clip`, `delete_clip`, `list_effects`,
`add_effect`, `add_title`, `add_track`, `seek`, `playback`, `undo`, `redo`,
`save_project`. Chaque action apparaît en direct et s'annule avec Ctrl+Z.
