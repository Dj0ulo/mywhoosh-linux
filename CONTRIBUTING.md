# Contributing to mywhoosh-linux

Contributions are welcome — whether you are a human developer or using an AI
coding agent.

## AI-assisted development

This repository has been written mainly by Claude. Pull requests and issues
created by AI agents are accepted and welcome alongside human contributions.

If you are using an agent to work on this repo (or want to understand the
architecture, build setup, and constraints yourself), all technical details live
in [`ENGINEERING.md`](ENGINEERING.md) and the component-level `ENGINEERING.md` /
`README.md` files. Point your agent there first.

## Reporting issues

When opening an issue, please include:

- Your install method (Container with Podman/Docker, or Lutris / Flatpak Lutris)
- Your Linux distribution, GPU, and Bluetooth adapter
- Your `session.log` file (see [`TROUBLESHOOTING.md`](TROUBLESHOOTING.md) for
  where to find it)

## Submitting pull requests

- Keep changes focused and explain what you tested.
- If you change anything that runs inside Wine or the container, test it in a
  real Wine prefix or container rather than only on the host.
- Make sure any changes follow the project constraints documented in
  [`ENGINEERING.md`](ENGINEERING.md).
