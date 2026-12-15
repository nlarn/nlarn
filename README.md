Welcome to NLarn!
=================

The goal of the game is to find the potion to cure your daughter from the
illness "dianthroritis" and bring it back home Time is finite - you only
have 300 mobuls to save her, and when you return to your home, the doctor
will tell you how much time is left. In NLarn, time is measured in mobuls;
a mobul consists of 100 turns. You can see the number of turns elapsed in
the status line below the map, prefixed with **T**.

The game consists of a home town, and two dungeons: the caverns of Larn and
the volcano. The potion is hidden inside the volcano, which is unfortunately
populated by dragons and demons. To be able to fight the latter, you have to
gain experience and wealth by fighting through the caverns. The equipment
available in the DND store in town is expensive, but will help you to survive
in the volcano long enough to find the potion. To earn money, you can collect
gems in the caverns and sell them to the bank. Town also offers the Larn
Trading Post (to sell, identify, and repair items), the College of Larn (to
improve attributes or commission scrolls), the Monastery of Larn (to remove
curses, heal wounds, and cure afflictions), and the Larn Revenue Service (to
pay taxes after winning the game for the first time).

The entrance of the caverns is depicted by the letter **O**; the shaft leading
down to the volcano by the letter **I**.

You can get help in the game by pressing **?** or **F1**.

NLarn can be played either in a terminal (`ncurses`) or in a graphical window
(`SDL2` / PDCurses), and includes translations into German, Spanish, French,
and Portuguese in addition to English.


## News and announcements

News about NLarn is posted on the [NLarn website](https://nlarn.github.io/).


## Game configuration

The game can be configured from the main menu, in-game via **Ctrl+P** (and
**Ctrl+A** for auto-pickup), directly in `nlarn.ini`, or via command-line
options.

The configuration is persisted in the file `nlarn.ini`. The game writes
the configuration to the directory `~/.nlarn` on Linux, BSD and macOS,
or to the folder `%LOCALAPPDATA%\nlarn` on Windows.

Comments above the individual settings explain the possible settings.

The following command-line options are supported:

- `-?`, `--help` - Show help options and exit
- `-h`, `--highscores` - Show highscores and exit (note that `-h` shows
  highscores rather than help)
- `-N`, `--no-autosave` - Disable automatic saving when switching levels
- `-D`, `--userdir=DIR` - Alternate directory for the config file and saved
  games
- `-w`, `--wizard` - Enable wizard mode
- `-v`, `--version` - Show version information and exit


## Heritage

NLarn is modeled after Larn, which was written by Noah Morgan in 1986.
There is a [Wikipedia article on Larn](https://en.wikipedia.org/wiki/Larn_%28video_game%29).

Later in the eighties, Phil Cordier created Ularn, an extended version of
Larn. It comes with more levels, items and adds character classes to the
game.

NLarn tries to maintain the atmosphere and story of the last version of
Larn (12.3) while improving game-play and user experience. Only a few of
the additions of Ularn have been included.


## Compiling NLarn

Instructions how to build NLarn on Linux, FreeBSD, macOS and Windows can
be found on a [wiki page](https://github.com/nlarn/nlarn/wiki/Building).


## Reporting bugs

Bug reports are very welcome. Please create an issue on the
[NLarn bug tracker](https://github.com/nlarn/nlarn/issues), where
known bugs and planned tasks are tracked.

If you have ideas for changes or additions to the game, feel free to create
an issue. A list of ideas is maintained on a
[wiki page](https://github.com/nlarn/nlarn/wiki/Ideas).


## License

NLarn is free software distributed under the terms of the GNU General Public
License, version 3 or (at your option) any later version. See `LICENSE` for
details.
