# The terminal interface

A full-screen interface for the terminal.

> **Status:** in development. The interface is not part of the published code yet; what is written here can change.

## Starting

The interface is a program of its own for the terminal. It opens a file or a folder:

```bash
vcol-tui shop.vcol
```

Until it is published, `vcol shell shop.vcol` gives all commands line by line, and `vcol head`, `cat` and `find` show tables.

## Moving around

A list on the left has files and tables, the large part shows rows. Arrow keys move, and the wheel of the mouse works where the terminal supports it.

## Changing data

A changed cell is only marked at first. Saving writes all marked changes as one change of the file.

## Keys

The list of keys is written when the interface is published. `?` shows it in the program.

---

[Back to the overview](README.md)
