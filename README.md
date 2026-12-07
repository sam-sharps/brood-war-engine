# Brood War Engine

This is a personal project I use to explore Brood War. I can ask an agent to script both sides of a game through an API, then watch the replay. If I’m curious about something the viewer doesn’t show, the agent can measure it in the open-source engine.

I started with OpenBW (Open Brood War) and heavily adapted its engine and renderer. I ran tons of replays through it and the actual Remastered client to track down differences and fix engine bugs.

Below are some simple examples of what I’ve used it for.

## Scouting a cross-spawn 9 Pool

I kept losing to cross-spawn 9 Pools and wanted to know when to send my scouting SCV. I’d normally have to test something like that by hand. This time I asked an agent to play out both scout timings so I could watch the replays.

When you scout after your first Depot, you see the lings leaving Zerg’s natural with 28.6 seconds to pull SCVs. When you scout at 12 supply, you miss the lings. The late Hatchery timing tells you it’s a 9 Pool, with 8.4 seconds until the lings arrive.

https://github.com/user-attachments/assets/da978dc6-3409-44b6-a2b4-cd154abc2764

[Play the scouting replays](https://fighting-spirit-scout-timings.sam-sharps.chatgpt.site/tvz.html)

The pros I know scout at 12, but at my level I run into cross-spawn 9 Pools all the time and I always die. 8.4 seconds is nowhere near enough time for me to react. This little test showed me that the Depot scout buys me about 20 extra seconds to pull SCVs against that rush.

## Where should Speed mine on Odyssey?

Odyssey has eight mineral patches stacked on top of each other. While casting Speed vs. Trap, Artosis wondered if extra SCVs would earn more by long-distance mining the natural. [Hear him ask at 3:28](https://www.youtube.com/watch?v=9Zc570787LY&t=208s)

I asked an agent to test it with Speed’s replay. In one game the workers follow Speed’s orders. In the other, eight SCVs mine the stack and every extra mineral SCV long-distance mines the natural.

The two openings tied on minerals at 3:45, when Speed’s natural Command Center finished. Both had delivered 2,968. The long-distance miners brought back 80 minerals from the natural, and the main produced 80 fewer.

https://github.com/user-attachments/assets/aa28c92c-b6a0-48f6-8f09-8263cd584d41

[Play the mining replays](https://fighting-spirit-scout-timings.sam-sharps.chatgpt.site/odyssey.html?policy=eight)

How many SCVs would it take for long-distance mining to pay off with just the main Command Center?

<img src="docs/figures/odyssey-mining.png" width="640" alt="Mining income on Odyssey for 1–24 SCVs. The two lines nearly overlap through 15. The stack jumps to 1,149 minerals/min at 16 and levels off. The split crew passes it at 22 and reaches 1,195 at 24, versus 1,138 on the stack.">

The first eight SCVs each get a patch. The ninth fills gaps while another hauls minerals home, adding just 29 minerals/min. The two builds stay within 9 minerals/min through 15 SCVs. At 15, a lone miner leaves its patch open and several SCVs can chase it. At 16, eight pairs keep every patch busy, so the 16th adds 137 minerals/min after the 15th added only 16. The stack levels off there. Long-distance mining nearly ties it at 21 SCVs and stays ahead from 22 through 24.

[Mining measurements and data](docs/odyssey-mining.md)

These are just two random questions I had about Brood War. With this project I could test either one just by asking an agent.

If you want to try it, install StarCraft: Remastered and point an agent at this repo.
