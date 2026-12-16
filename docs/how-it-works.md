# How this fork's additions work

Three things this fork adds to Files decide something each time they're used: what to list, which window to use, and whether a server is still there. This page draws how. It's about the fork only; the rest of Files is as in [omacom/folio](https://github.com/omacom/folio).

- [Open Folders](#open-folders)
- [Folders open on the workspace you're on](#folders-open-on-the-workspace-youre-on)
- [A pinned share whose server may be gone](#a-pinned-share-whose-server-may-be-gone)

## Open Folders

```mermaid
flowchart TD
    A["A window or a dialog opens,<br>or is come back to"] --> B["Read in folio.conf<br>what to list"]
    B --> C["Files windows:<br>this process's, and the<br>others' over D-Bus"]
    B --> D["Terminals:<br>from /proc"]
    B --> E["Obsidian, if it runs:<br>the files in its tabs"]
    C --> F["Put together, last used first,<br>each folder once, 12 at most"]
    D --> F
    E --> F
    F --> G{"Anything to list?"}
    G -->|Yes| H["Open Folders,<br>at the foot of the sidebar"]
    G -->|No| I{"Something<br>turned off?"}
    I -->|Yes| J["A row to choose<br>what to list"]
    I -->|No| K["No section"]
```

Everything is asked at once, and shown together so rows don't move under the pointer. Another Files that doesn't answer within a second, or a vault that can't be read within one, is left out. No folder is looked up on disk to be listed.

A window doesn't list its own folder, unless a terminal or another window is there too. Terminals at home are left out, and so are containers', whose folders aren't the ones here. A right-click on the list chooses what's in it.

Code: [`openfolders.cpp`](../src/openfolders.cpp), [`windows.cpp`](../src/windows.cpp), [`Sidebar.qml`](../src/Sidebar.qml).

## Folders open on the workspace you're on

```mermaid
flowchart TD
    A["folio PATH, xdg-open,<br>or Show in folder"] --> B{"Hyprland running,<br>and reuseWindow on?"}
    B -->|No| N["A new window"]
    B -->|Yes| C{"A Files window on<br>the workspace in front?"}
    C -->|No| N
    C -->|Yes| D["The one used last<br>is given the keyboard"]
    D --> E["Its process is asked<br>to show the folder"]
    E --> F{"A dialog up in it,<br>or no answer<br>within a second?"}
    F -->|Yes| N
    F -->|No| H["It goes to the folder.<br>Back returns"]
```

Wayland doesn't let a process tell which of its windows Hyprland means. So Hyprland gives that window the keyboard, and the folder is shown in the window that has just got it.

The request says until when it holds. A Files that was held up doesn't go to the folder later, once a new window has been opened instead. Windows on other workspaces are never touched, and `folio` without a folder always opens a window.

Code: [`workspace.cpp`](../src/workspace.cpp), [`filemanager1.cpp`](../src/filemanager1.cpp), [`main.cpp`](../src/main.cpp), and `showHere()` in [`windows.cpp`](../src/windows.cpp).

## A pinned share whose server may be gone

```mermaid
sequenceDiagram
    actor You
    participant W as Window
    participant T as Thread apart
    participant G as GVfs
    You->>W: Click a pinned share
    alt No mount for it
        W->>G: Mount it
        G-->>W: Mounted, or why not
    else Mounted already
        W->>T: Is the folder there?
        Note over W: Says it's connecting,<br>and goes on working
        T->>G: Look at the folder
        alt It's there
            G-->>T: Yes
            T-->>W: Yes
            W->>You: The folder
        else The server doesn't answer
            G--xT: An error, or nothing
            W->>You: Couldn't connect,<br>in 10 seconds at most
        end
    end
```

GVfs keeps a mount whose server can't be reached any more, for example after leaving a VPN, and each look at it then takes seconds. Made by the window itself, those looks would freeze it.

Going anywhere else meanwhile gives up on the share, without a word. Once GVfs says a share is mounted, the mount is looked for in the same way before it's gone into. So is a folder of a mounted share picked in Open Folders.

Not covered: being in a folder of the share when its server goes, or going back to one, can still hold the window up for a few seconds.

Code: `mount()`, `lookOnTheWay()` and `arriveOnceThere()` in [`backend.cpp`](../src/backend.cpp), `look()` in [`mounter.cpp`](../src/mounter.cpp).
