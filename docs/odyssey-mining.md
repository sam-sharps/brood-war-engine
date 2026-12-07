# Measuring mining income on Odyssey

The replay comparison follows Speed’s opening through the completion of his natural Command Center. The graph measures how much a fixed crew can earn on the same spawn with only the main Command Center.

## Worker orders

Each crew starts a fresh game on Speed’s spawn with his map and seed. For crews smaller than four, the extra starting workers stay idle. Larger crews train their SCVs at the main Command Center. Two Supply Depots placed away from the mineral routes provide enough supply. Each new SCV receives its order on the frame it finishes.

In the all-main run, the SCVs click the same field Speed clicked in the stack. In the split run, the first eight do the same. Every extra worker long-distance mines the natural and brings its load back to the main. I tested all seven natural fields with one long-distance miner. The westernmost field tied for the most minerals delivered and returned the first load soonest, so I used it for every crew. An SCV sent into fog moves toward the field and clicks it as soon as it has vision.

## Counting income

When the last SCV receives its order, each mineral field at the main and natural gets 50,000 minerals so it can last for the whole test. Worker positions, queues and cargo carry through. The crew then mines for 30 game minutes before counting starts.

I compare the two builds over the same three consecutive ten-minute blocks for each worker count. I take the first such window where the fastest and slowest block differ by at most 1% of their mean in each build. The graph shows the total minerals delivered during those 30 minutes, divided by elapsed game minutes. Cargo counts when a worker unloads at the main CC. Patch idle time is the percentage of available patch time with nobody actively mining.

Every crew passed in the first three blocks, so all points use minutes 30–60 after the last SCV joined. I kept the games running to minute 180 and moved the window forward in ten-minute steps. The split crew came out ahead at 22, 23 and 24 SCVs every time.

[Rates and patch idle time by crew](figures/odyssey-mining.csv) · [Deliveries by individual SCV](figures/odyssey-mining-workers.csv)
