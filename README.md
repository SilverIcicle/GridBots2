# GridBots

**Write a robot. Watch it fight. Or let evolution write it for you.**

![Four bots fighting in a maze](gridbot![Uploading gridbots.gif…]()
<img width="600" height="632" alt="gridbots" src="https://github.com/user-attachments/assets/fcbf26be-9bf4-4225-8ad5-76c39641cc4e" />
s.gif)

You never control your robot during a match. Only your script does. Four robots
fight on a 40x40 grid, building walls, mines, turrets and more. Evolution mode
mutates a champion script over thousands of generations and keeps what wins.

## Play (Windows)

1. Download the program from [Releases](../../releases).
2. For sample bots, click **Code**, then **Download ZIP**, and look in `bots`.
3. Run the program, click **Load .gb** on each robot card, then press **Play**.

## Your first bot

Save this as `mybot.gb` and load it:

```
scan ahead 1
if seen == ENEMY then
  attack
elif seen == WALL then
  turn right
else
  move
end
```

## More

[Full guide](docs/FULL_GUIDE.md): script language, evolution, settings and building from source.

Licensed under GPL-3.0.
