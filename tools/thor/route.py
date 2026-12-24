# SPDX-License-Identifier: GPL-3.0-or-later
"""The route through Shadow of the Colossus that tools/thor-test.py drives. It only goes where touches at fixed times get to the same place every time."""
import time

from . import picture
from .game import CROSS, DOWN, LEFT, OPTIONS, RIGHT, WORLD, Stuck

# What each section is called in the report, and how its pictures are compared: "place" (every run stands at the same place), "film" (it goes on by itself:
# only with pictures of about the same moment), or None (the runs end at different places: somebody has to look). The number is how many tiles good runs
# of one version differ by there (picture.py): with the hero and the sky filling the picture it is more than standing still. The last one: whether the
# frame rate is measured there. The walk is not compared: a stutter makes it end nearer or farther, and good runs then differ as much as if things were missing.
SECTIONS = {
    "shrine": ("In front of the Shrine", "place", 8, True),
    "up": ("Camera up, to the top of the Shrine", "place", 28, False),
    "down": ("Camera down, to grass, rocks and flowers", "place", 12, False),
    "walk": ("Walk through the field to the Shrine", None, 0, True),
    "turn": ("Camera turned to the side", None, 0, True),
    "film": ("Opening cutscene", "film", 8, True),
    "inside": ("Inside the Shrine, loaded with Continue", "place", 8, True),
}
MENU = ("film", "inside")      # reached through the menu, in runs of their own
UNAVAILABLE = [
    ("Field ride", "the horse walks about by itself, so touches at fixed times often miss it"),
    ("Forest crossing", "minutes of riding away, and a small difference in the way ends somewhere else"),
    ("Tower, fight, death and the reload after it", "the way there needs somebody who plays"),
]


def shots(game, name, count):
    for i in range(count):
        game.shot(f"{name}-{i + 1}")


def world(game):
    """In the world in front of the Shrine, without opening a save (the start option "nointro")."""
    game.world_s = game.until(WORLD, 90)
    time.sleep(9)           # the picture appears, and the shaders of the place are compiled
    game.ready_s = round(time.time() - game.begin, 1)
    shots(game, "shrine", 3)        # before the hero gets bored and starts to play with the sword
    game.screen("screen")
    with game.section("shrine"):
        time.sleep(10)
    game.stick(RIGHT, 0, 1, 3)      # the camera stops at its limit, so this always ends at the same place
    time.sleep(0.7)
    shots(game, "up", 3)
    game.stick(RIGHT, 0, -1, 4)
    time.sleep(0.7)
    shots(game, "down", 3)
    with game.section("walk"):
        game.stick(LEFT, 0, 1, 7)
    time.sleep(1)
    shots(game, "walk", 3)
    with game.section("turn"):
        game.stick(RIGHT, 1, 0, 5)
    shots(game, "turn", 1)


def menu(game):
    """As a player starts it: the opening cutscene, the title, Continue, and the save."""
    time.sleep(14)
    while True:
        game.shot("wait")
        if not picture.empty(picture.small(game.read("wait"))):
            break
        if time.time() - game.begin > 60:
            raise Stuck("the opening cutscene did not appear")
    game.film_s = round(time.time() - game.begin, 1)
    with game.section("film"):
        time.sleep(8)
    shots(game, "film", 6)
    game.tap(OPTIONS)
    time.sleep(1.2)
    for _ in range(3):              # Display, Audio, Open Photo Mode, Skip Cinematic
        game.tap(DOWN, 80)
        time.sleep(0.4)
    game.tap(CROSS)
    time.sleep(4)
    game.tap(CROSS)                 # Press Any Button
    time.sleep(5)
    begin = time.time()
    game.tap(CROSS)                 # Continue
    game.until("SAVEDATA0ShadowProgress0' mounted", time.time() - game.begin + 15)
    game.until(WORLD, time.time() - game.begin + 60)
    game.load_s = round(time.time() - begin, 1)
    time.sleep(9)
    shots(game, "inside", 3)
    with game.section("inside"):
        time.sleep(8)
