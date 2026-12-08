# Route table updates

`sql/playerbots_dungeon_route.sql` is the complete route table: a fresh install loads only that
file. It always contains the result of every update below.

An existing install applies the update files it does not have yet, in name order. Each change to
the route table ships as a numbered pair:

| File | Content |
|---|---|
| `NNNN_<topic>.sql` | the change (usually: replace one dungeon's route) |
| `NNNN_<topic>.rollback.sql` | restores the rows exactly as they were before `NNNN_<topic>.sql` |

- `NNNN` is the next free four-digit number (`0001`, `0002`, ...); never renumber a published file.
- The same change goes into `data/dungeon_routes.csv`, `data/routes.tsv` and the base SQL in the
  same pull request. `tools/route_insert.py` writes all of them, including both update files.
- A heroic dungeon id has its own rows (a heroic run takes its route by the heroic id alone) and they must
  equal the normal route's rows, apart from the `heroic_only` rows. After a change to a normal route,
  `tools/heroic_sync.py` copies it to the heroic id in the same pull request (it writes the update pair for
  the heroic ids); `tools/check_route_sql.py` fails when a heroic route differs.
- `python3 tools/check_route_sql.py` must pass (CSV == base SQL, heroic routes at parity). With database access,
  `--upgrade-from <rev> --mysql "<cmd>"` also proves that the base SQL of `<rev>` plus the new
  updates equals a fresh install; rollback files are not part of that path.
- Every file replaces its dungeons' routes in one step (the new rows are staged first, then swapped in
  inside one transaction). If loading a file stops with an error, the previous routes stay in place;
  report the complete error text with the file name. `tools/check_route_sql.py` refuses a file that
  does not have this form, and `tools/route_insert.py` writes it.
- The worldserver reads the table at startup only: restart it after applying an update.
