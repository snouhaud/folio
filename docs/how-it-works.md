# How this fork's additions work

Three things this fork adds to Files decide something each time they're used: what to list, which window to use, and whether a server is still there. This page draws how. It's about the fork only; the rest of Files is as in [omacom/folio](https://github.com/omacom/folio).

- [Open Folders](#open-folders)
- [Folders open on the workspace you're on](#folders-open-on-the-workspace-youre-on)
- [A pinned share whose server may be gone](#a-pinned-share-whose-server-may-be-gone)

## Open Folders

```mermaid
flowchart TD
    A["A window or a dialog opens, or is come back to"] --> B["Read in folio.conf what to list"]
    B --> C["Files windows: this process's, and the others' over D-Bus"]
    B --> D["Terminals: from /proc"]
    B --> E["Obsidian, if it runs: the files in its tabs"]
    C --> F["Put together, last used first, each folder once, 12 at most"]
    D --> F
    E --> F
    F --> G{"Anything to list?"}
    G -->|Yes| H["Open Folders, at the foot of the sidebar"]
    G -->|No| I{"Something turned off?"}
    I -->|Yes| J["A row to choose what to list"]
    I -->|No| K["No section"]
```

Everything is asked at once, and shown together so rows don't move under the pointer. Another Files that doesn't answer within a second, or a vault that can't be read within one, is left out. No folder is looked up on disk to be listed.

A window doesn't list its own folder, unless a terminal or another window is there too. Terminals at home are left out, and so are containers', whose folders aren't the ones here. A right-click on the list chooses what's in it.

Code: [`openfolders.cpp`](../src/openfolders.cpp), [`windows.cpp`](../src/windows.cpp), [`Sidebar.qml`](../src/Sidebar.qml).

## Folders open on the workspace you're on

```mermaid
flowchart TD
    A["folio PATH, xdg-open, or Show in folder"] --> B{"Hyprland running, and reuseWindow on?"}
    B -->|No| N["A new window"]
    B -->|Yes| C{"A Files window on the workspace in front?"}
    C -->|No| N
    C -->|Yes| D["The one used last is given the keyboard"]
    D --> E["Its process is asked to show the folder"]
    E --> F{"A dialog up in it, or no answer within a second?"}
    F -->|Yes| N
    F -->|No| H["It goes to the folder. Back returns"]
```

Wayland doesn't let a process tell which of its windows Hyprland means. So Hyprland gives that window the keyboard, and the folder is shown in the window that has just got it.

The request says until when it holds. A Files that was held up doesn't go to the folder later, once a new window has been opened instead. Windows on other workspaces are never touched, and `folio` without a folder always opens a window.

Code: [`workspace.cpp`](../src/workspace.cpp), [`filemanager1.cpp`](../src/filemanager1.cpp), [`main.cpp`](../src/main.cpp), and `showHere()` in [`windows.cpp`](../src/windows.cpp).

## A pinned share whose server may be gone

```mermaid
flowchart TD
    A["Click a pinned share"] --> B{"Does GVfs have a mount for it?"}
    B -->|No| C["GVfs is asked to mount it"]
    C --> D{"Mounted?"}
    D -->|No| E["Says why not"]
    D -->|Yes| F["Looked for on a thread apart, while the window goes on working"]
    B -->|Yes| F
    F --> G{"What comes first?"}
    G -->|It's there| H["The folder"]
    G -->|An error, or 10 seconds| I["Says it couldn't connect"]
    G -->|Going somewhere else| J["Given up on, without a word"]
```

GVfs keeps a mount whose server can't be reached any more, for example after leaving a VPN, and each look at it then takes seconds. Made by the window itself, those looks would freeze it.

Going anywhere else meanwhile gives up on the share, without a word. Once GVfs says a share is mounted, the mount is looked for in the same way before it's gone into. So is a folder of a mounted share picked in Open Folders.

Not covered: being in a folder of the share when its server goes, or going back to one, can still hold the window up for a few seconds.

Code: `mount()`, `lookOnTheWay()` and `arriveOnceThere()` in [`backend.cpp`](../src/backend.cpp), `look()` in [`mounter.cpp`](../src/mounter.cpp).
