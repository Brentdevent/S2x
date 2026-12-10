# WWII HQ orders and Quartermaster contracts

The bundled calendar has 554 distinct offer IDs. It uses two dated retail captures, a player-verified weapon calendar, contemporary weekly reset reports and the supported PC game's challenge tables. The server-side selection algorithm for the other slots has not been recovered. Their combinations and repeat intervals are S2x choices. The definitions and the ordered membership of every board are in [achievement_offers.json](achievement_offers.json).

| Board | Stock rows by numeric ID | Previously bundled | Now bundled | Rotation |
| --- | ---: | ---: | ---: | --- |
| Multiplayer daily | 382 | 36 | 219 | 63 days, six visible cards |
| Multiplayer weekly | 76 | 18 | 45 | 25 weeks, three cards, plus three seasonal boards |
| Multiplayer special | 69 | 39 | 56 | 56 days, one card |
| Quartermaster contract, kind 4 | 169 | 18 | 130 | 48 days, nine MP contracts. Four additional Moonraven IDs belong to Zombies |
| Zombies daily | 66 | 24 | 62 | 15 days, six cards |
| Zombies weekly | 17 | 9 | 14 | Nine weeks, three cards |
| Zombies special | 4 | 4 | 4 | Four days, one Stormraven unlock |
| Zombies contract, kind 11 | 25 | 12 | 24 | Seven days, nine contracts |

A stock row can describe an experiment, an entitlement, a time-limited playlist or an objective without a usable event. Alternative descriptors for a single card count as separate IDs. Each mode allows three active dailies, three weeklies and three ordinary contracts. Specials use a single active slot. [Activision's contracts and orders guide](https://support.activision.com/uk/en/call-of-duty--wwii/articles/contracts-and-orders-in-call-of-duty-wwii)

## Retail boards

The numbers below are **one-based positions** within each kind's `sets` array. The captures contain the complete daily, weekly and ordinary contract lists for both modes. S2x schedules its special orders and the Moonraven unlock chain separately.

| Retail period starting at 17:00 UTC | MP daily / weekly / contracts | Zombies daily / weekly / contracts | Capture |
| --- | --- | --- | --- |
| Wednesday, August 26, 2026. Weekly period began August 25 | 28 / 6 / 4 | 7 / 4 / 7 | August 27 at 10:26 and 12:59 UTC |
| Sunday, September 27, 2026. Weekly period began September 22 | 60 / 10 / 36 | 9 / 8 / 4 | September 28 at 08:47 UTC |

Both captures return the same weekly triples four weeks apart. The MP daily response contains 18 descriptors for six slots. Seven variants share the rifle slot and seven share the general kills slot. The stock `ShouldDisplayChallengeByID` filter selects the player's hash cohort and, where applicable, the reward level stored in the HQ profile. S2x sends the grouped alternatives together. The hidden-reward general kills variants use the captured target of 50. Their presentation-table fallback is 5.

The source is `ae_process_response_enter` for `get_scheduled_user_achievements` in completed PC Demonware captures. `NextPeriodStartTimes` dates the response. A `get_user_achievements` response can supply an individual accepted offer's terms, but cannot date its companions. The hashes identify the original JSONL files without publishing account data.

| UTC filename prefix | Sequence | File SHA-256 |
| --- | ---: | --- |
| `20260827T102626Z` | 1094 | `876fab839234b6e6426db26501c7e5eb9c37066bbc2444f23dbfb4063968ed7f` |
| `20260827T125931Z` | 1087 | `d9e6850fb9d753d0ef1d174b561beed9fe5def9e9df0c113b3d513e5237f64fa` |
| `20260928T084714Z` | 1221 | `738c7aea81ac13ed63e0ba7753f9ad763bc2d30052170cd0cccdc7a484cc32d3` |

### Multiplayer weapon slots

Howard's daily weapon uses a 63-day sequence with 60 distinct Epic or Heroic variants. Combatant, Combatant II and Dude Up II each appear twice. The Quartermaster's weapon uses an independent 48-day sequence. December 1, 2025 is an anchor for King and Country II and the Erma EMP. August 26 pairs Royalty with the GPMG. September 27 pairs Commander with the Stinger. The sheet supplies the quantity, rarity, timed-contract duration and price. The local `statsTable` identifies the inventory GUID for each variant, including The Lion for the ZK-383. The other offers sharing each weapon's board were assembled for S2x except on the two captured boards above. [Daily weapon and outfit matrix](https://docs.google.com/spreadsheets/d/1gR5bVkirLhHX1dg5UZ9xdtYXU0utHddq6rVoJGTjdV0/edit) · [Player verification](https://www.reddit.com/r/WWII/comments/18h3qod/the_updated_current_matrix_of_daily_weapons_and/) · [Earlier rotation record](https://www.reddit.com/r/WWII/comments/geb8kj/current_daily_weapon_contract_and_order_rotation/)

### Historical weekly triples

Contemporary reset reports identify the following groups and their Tuesdays. S2x uses the 17:00 UTC cutoff from the later PC captures for these historical boards as well. Each target and board maps back to TU26 using the numeric achievement ID. For example, ID 20 presents as `daily_ch_kills_tdm` in the UI table. The Achievement Engine calls it `weekly_ch_kills_tdm`, classifies it as weekly and receives a single qualifying event for 25 kills in a TDM match.

| Retail Tuesday | S2x position | Recorded objectives | Source |
| --- | --- | --- | --- |
| November 7, 2017 | 22 | 75 multikills, 50 HQ duels won, 20 objective-mode wins | [November 7 report](https://mp1st.com/news/cod-ww2-weekly-reset-new-weekly-orders-available) |
| November 14 and December 5, 2017 | 23 and 1 | 75 fire kills, 30 scorestreak calls, 200 explosive kills | [November 14](https://mp1st.com/news/cod-ww2-weekly-orders-reset-november-14) · [December 5](https://mp1st.com/news/cod-ww2-weekly-orders-reset-december-5) |
| November 21, 2017 | 24 | 25 wins, 500 kills, 25 kills in one TDM match | [November 21 report](https://mp1st.com/news/cod-ww2-weekly-orders-reset-november-21) |
| November 28, 2017 | 25 | 75 multikills, 25 wins, 200 explosive kills | [November 28 report](https://mp1st.com/news/cod-ww2-weekly-orders-reset-november-28) |
| December 12, 2017 | Annual week containing December 12 | 250 Infantry and 250 Armored kills on winter maps, 30 long-range kills | [December 12 report](https://mp1st.com/news/cod-ww2-weekly-orders-reset-december-12) |
| December 19, 2017 | Annual week containing December 19 | 250 Airborne and 250 Mountain kills on winter maps, 25 wins | [December 19 report, MP1st archive](https://mp1st.com/page/1740) |
| January 2, 2018 | Annual week containing January 2 | 250 kills each with Infantry, Airborne and Mountain on winter maps | [January 2 report](https://mp1st.com/news/call-of-duty-wwii-weekly-reset-january-2-new-weekly-orders-available) |

S2x replays the winter triples during these three anniversary weeks. Retail ran Winter Siege as a limited event. Each anniversary board lasts from Tuesday at 17:00 UTC through the following Tuesday reset, including across New Year. Winter division orders pay one Winter Supply Drop (item 75). Extreme Range retains the existing S2x Rare Supply Drop. [Activision's Winter Siege announcement](https://investor.activision.com/static-files/fa63df92-39fe-4b61-b9ae-9bcaaebce9a9)

## S2x boards and eligibility

All other full boards are assembled for S2x. The compatible day-to-day combinations, the 25-week loop and the annual replay are local scheduling decisions. Every bundled definition is reachable. The scheduler uses whole UTC periods since January 1, 1970 for daily boards and Tuesday, January 6 for weeklies, both at 17:00. Local time, DST, launch time and the order in which the player opens the menus do not affect the index.

The stock PC sources are `mp/periodicChallengeTable.csv` for display, targets, timers, tokens and eligibility, `dw/dwGameChallenges.csv` and `dw/dwGameEvents.csv` for tracking, `mp/hashRanges.csv` for cohort membership, and `mp/statsTable.csv` and `mp/supplyDropTypes.csv` for rewards. Join the challenge tables by numeric ID. Use the DW name for activation and persistence. Stock MP script `1128` and Zombies scripts `_events_z` and `_achievement_engine_z_utils` supply the gameplay conditions for backend-evaluated rows. For example, the Zombies defense contract credits the stock health-checked defense event, and a wave streak credits its qualifying absolute count once. Unrelated objective completions and ordinary wave reports cannot satisfy those cards.

TU26 reports some War objective captures as Domination captures, including the sixth capture in a match. S2x checks the originating match's game type before crediting these events to the host or relaying them to another player.

Four 200-credit MP dailies stay out of the rotation. Touchdown reports only the second touchdown in a match. War Cavalry misses demolitions. Two for One checks the final kill's weapon, which cannot establish that one grenade caused both kills. War Grenadier's event and target do not match its displayed objective. Their ten slots on S2x boards use other 200-credit dailies. Previously accepted copies retain their saved progress, tracking rules and rewards.

For new ordinary offers without a captured payout, S2x uses its established 200 Armory Credits daily or a mode-appropriate Rare Supply Drop for weeklies and contracts. Captured targets and supported reward descriptors take precedence over stock defaults. On the September MP board, finishing first in TDM originally granted a 20-minute bonus XP counter and an increment item. S2x pays 200 Armory Credits for this card because its claim service supports permanent items and currency. The other cohort cards keep their captured payouts. Missing weapon SKUs use their recorded price and captured token product. Missing ordinary SKUs use the existing S2x price tier. The captured Marketplace resources continue to take precedence. Existing 200 CP weeklies and 100 CP contracts keep their payouts. Assembled contract boards reserve a CP contract slot, while the two captured boards retain their recorded membership.

The MP special cycle retains the one-time weapon unlocks and repeatable bribes restored by S2x. Additional stock reissue IDs use their named bribe type and quantity, including the five Premium Bribes (item 141). These reissues follow S2x's bribe policy. The original event windows for each reissue are unresolved. Twitch entitlements, conversion-only offers, chained promotions with missing grant steps, unidentified generic bribes, retired playlists, weapon variants missing from the dated calendar with unverified terms, and experiments promising an unsupported timed XP grant stay outside the ordinary pools.

The player calendar also records eight recurring 1,000-kill Zombies outfit rewards. The installed game's four Moonraven IDs are inventory-gated contracts with distinct objectives. The four Stormraven IDs are special orders with distinct objectives. Their four-day S2x sequence agrees with the four Stormraven dates in the eight-day calendar. The independent identities and reward definitions for the late generic-kill version are unresolved. S2x retains the paid Moonraven chain, the one-time Stormraven claims and saved progress on both. [Dated outfit calendar and scope](https://www.reddit.com/r/WWII/comments/171jesc/call_of_duty_wwii_daily_weapons_zombie_uniforms/)

The eight remaining ordinary Zombies rows have gaps in their tracking evidence.

| Stock objective | Missing evidence |
| --- | --- |
| Buy every Blitz in a game | The game reports distinct Blitz purchases. Event 36 contains a count but no map or map-specific completion total. |
| Harvest Meuchler spines in the fog, flee zombies, unlock the Darkest Shore freezer, earn objective medals, distract zombies with Frontline | The individual script counters or objective names do not identify a qualifying Achievement Engine event with the required conditions and units. |
| Complete boss battles | The shared boss-reporting path in the examined TU26 script disables the two general boss-completion events. |
| Kill zombies with special weapons | The prediction row asks for bit 31 of the kill flags. The examined kill producers do not establish which weapons set that bit. |

## From an offer to a claim

`achievement/orders.cpp` selects the period, emits the scheduled descriptors and resolves token redemption. Stock LUI filters cards and looks up the token's price in the Quartermaster's type-100 SKUs. `marketplace/purchase.cpp` charges Armory Credits and issues one token. An unused token can activate the original contract after it leaves the board. `achievement/store.cpp` persists the activation's target, reward promise, progress, remaining match time and transaction receipts. `component/demonware/order_tracking.cpp` matches gameplay in the active mode. `achievement/claim.cpp` grants the saved reward atomically. Changing boards leaves accepted and claimable work in the player's active list.

The original fixed rotations came from `6fd8e65` and `2a93c06`. `335d142` replaced individual cohort rows that could leave an empty daily slot. `5e01521` expanded the local daily and weekly sets. `edd9249` and `ebaddee` restored historical MP specials. `50c9967` and `f513164` introduced and increased the CP rewards. `7f9dc25` and `fdc6766` restored the character objectives and their Zombies mode boundary.

## Verification

The native scheduler produced the same 2,610 MP and Zombies responses in two fresh processes. Checks covered 427 consecutive days of weapon orders and contracts, the dated retail boards, and the seconds immediately before, at and after reset. Every bundled ID appeared. The 160 existing offer definitions matched the preceding catalog.

The PC game loaded six visible daily orders, three weeklies, one special and nine priced ordinary contracts in each mode on the test date. An isolated profile bought a 5,000-credit weapon token, restarted, redeemed it after reset, and claimed the weapon once across transaction retries. An accepted daily also survived reset and restart. All 554 reward descriptors passed through the local claim service. Gameplay checks used the stock event producers and representative positive and negative events. Completing every objective in a live match remains unverified.
