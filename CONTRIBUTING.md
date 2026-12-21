# Contributing to Hazel

Start with the [engine guide](docs/development.md). Use a recursive checkout and keep the pinned dependencies. When reporting a bug, include the revision, OS, GPU, build configuration, steps and first error. Say whether it happened in the editor, Play or an exported game. For an export issue, include the relevant Build Settings choices. Remove personal paths, private assets and saved player data from attachments. A small project that reproduces the issue helps.

Keep changes focused. Add a regression for the behavior you changed and run the closest test. For editor changes include the interaction and a screenshot. For rendering changes compare the same camera and settings in both hosts. State which platforms you tested.

Include source and licenses for new dependencies and artwork. Leave local projects, build output and captures out of pull requests. Check links from the [manual](docs/README.md) when editing a guide.
