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
