-- Sneed's Shredder names the encounter it belongs to: its kill credit is Sneed, entry 643 (`encounter=643`). Scarlet Commander
-- Mograine and Sandfury Executioner have no encounter row; `encounter=-` records that for tools/validate_routes.py (the
-- worldserver finds no encounter for them either way). Replaces the Deadmines, Scarlet Monastery Cathedral and Zul'Farrak routes.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Deadmines
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(6,36,0,'Deadmines','-',1,'boss','Rhahk\'Zor',644,-192.9,-448.2,54.4,''),
(6,36,0,'Deadmines','-',2,'boss','Sneed\'s Shredder',642,-289.5,-513,49.7,'Sneed pops out after shredder dies (script); encounter=643'),
(6,36,0,'Deadmines','-',3,'optional','Goblin Craftsman',1731,-183.2,-564.6,51.2,'goblin foundry: the ramp\'s goblins are pulled one by one before Gilnid, or they join him'),
(6,36,0,'Deadmines','-',4,'optional','Goblin Craftsman',1731,-188.7,-600.5,36.6,'goblin foundry: ramp 2'),
(6,36,0,'Deadmines','-',5,'optional','Goblin Craftsman',1731,-203.3,-602.7,30.4,'goblin foundry: ramp 3'),
(6,36,0,'Deadmines','-',6,'optional','Goblin Engineer',622,-209.0,-590.7,21.0,'goblin foundry: bottom of the ramp'),
(6,36,0,'Deadmines','-',7,'optional','Goblin Craftsman',1731,-209.6,-568.1,21.0,'goblin foundry: floor west'),
(6,36,0,'Deadmines','-',8,'optional','Goblin Engineer',622,-196.8,-582.3,21.0,'goblin foundry: floor centre'),
(6,36,0,'Deadmines','-',9,'optional','Goblin Engineer',622,-208.0,-546.8,19.3,'goblin foundry: floor north'),
(6,36,0,'Deadmines','-',10,'optional','Goblin Craftsman',1731,-186.9,-553.6,19.3,'goblin foundry: by Gilnid north'),
(6,36,0,'Deadmines','-',11,'optional','Goblin Craftsman',1731,-198.9,-603.8,19.3,'goblin foundry: by Gilnid south'),
(6,36,0,'Deadmines','-',12,'boss','Gilnid',1763,-177.4,-574.5,19.3,''),
(6,36,0,'Deadmines','-',13,'use','Defias Gunpowder',17155,-106.409,-617.284,13.8495,'powder keg - opening it brings Defias Taskmasters'),
(6,36,0,'Deadmines','-',14,'use','Defias Cannon',16398,-107.562,-659.674,7.21211,'loaded with the gunpowder - blows the Iron Clad Door'),
(6,36,0,'Deadmines','-',15,'door','Iron door to Ironclad Cove',16397,-100.502,-668.771,7.41049,'Defias Gunpowder on cannon / rogue lockpick'),
(6,36,0,'Deadmines','-',16,'optional','Defias Pirate',657,-98,-716,9,'ship deck: first group (a Pirate; a Squallshaper about 21 yd north joins as an add)'),
(6,36,0,'Deadmines','-',17,'optional','Defias Pirate',657,-82,-727,9,'ship deck: second group (a Pirate and its Companion)'),
(6,36,0,'Deadmines','-',18,'optional','Defias Squallshaper',1732,-47,-729,9,'ship deck: third group (two Squallshapers and a Pirate); the fourth deck group joins it'),
(6,36,0,'Deadmines','-',19,'boss','Mr. Smite',646,-22.8,-797.3,20.4,'stealthed elites first'),
(6,36,0,'Deadmines','-',20,'boss','Captain Greenskin',647,-59.6,-820.1,41.6,'on ship'),
(6,36,0,'Deadmines','-',21,'boss','Edwin VanCleef',639,-87.4,-819.9,39.3,'cabin; adds'),
(6,36,0,'Deadmines','-',22,'optional','Cookie',645,-67.6,-853.7,17.1,'after VanCleef');

-- Scarlet Monastery - Cathedral
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',1,'optional','Scarlet Centurion',4301,1061.5,1386,30,'nave entrance: south pair'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',2,'optional','Scarlet Centurion',4301,1061.5,1410.5,30,'nave entrance: north pair'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',3,'optional','Scarlet Champion',4302,1087,1392,30,'nave west: central group'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',4,'optional','Scarlet Centurion',4301,1100,1422,30,'nave: north lane'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',5,'optional','Scarlet Champion',4302,1103,1380,30,'nave: south lane'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',6,'optional','Scarlet Champion',4302,1127,1393,30,'nave east: central group'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',7,'optional','Scarlet Champion',4302,1124,1415,30,'nave east: north lane'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',8,'optional','High Inquisitor Fairbanks',4542,1158.9,1354.3,30.4,'hidden room'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',9,'boss','Scarlet Commander Mograine',3976,1153.9,1398.4,32.6,'clear whole cathedral first; encounter=-'),
(164,189,0,'Scarlet Monastery - Cathedral','Cathedral',10,'event','High Inquisitor Whitemane',3977,1202.1,1399.1,29.1,'enters + resurrects Mograine (scripted)');

-- Zul'Farrak
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(24,209,0,'Zul\'Farrak','-',1,'boss','Theka the Martyr',7272,1778,859.7,8.9,''),
(24,209,0,'Zul\'Farrak','-',2,'boss','Antu\'sul',8127,1815.8,670.4,15,''),
(24,209,0,'Zul\'Farrak','-',3,'boss','Witch Doctor Zum\'rah',7271,1912.2,1016.1,11.6,''),
(24,209,0,'Zul\'Farrak','-',4,'boss','Sandfury Executioner',7274,1886.8,1289.9,46,'pyramid top, drops Executioner\'s Key; encounter=-'),
(24,209,0,'Zul\'Farrak','-',5,'use','Troll Cage',141070,1890.96,1294.47,48.1535,'opened with Executioner\'s Key - the waves come up the stairs at once'),
(24,209,0,'Zul\'Farrak','-',6,'talk','Weegli Blastfuse',7607,1881.05,1297.36,48.419,'once the crew is downstairs: he blows the End Door - first, or he turns hostile with Bly'),
(24,209,0,'Zul\'Farrak','-',7,'talk','Sergeant Bly',7604,1882.89,1299.27,48.3843,'after Weegli: Bly and his crew turn hostile'),
(24,209,0,'Zul\'Farrak','-',8,'required','Sergeant Bly',7604,1883.82,1200.83,8.87,'fought where the crew waits downstairs'),
(24,209,0,'Zul\'Farrak','-',9,'event','Nekrum Gutchewer',7796,NULL,NULL,NULL,'wave 3'),
(24,209,0,'Zul\'Farrak','-',10,'event','Shadowpriest Sezz\'ziz',7275,NULL,NULL,NULL,'wave 3'),
(24,209,0,'Zul\'Farrak','-',11,'door','End Door',146084,1854.53,1142.89,16.0846,'blown by Weegli (opener=7607); Ukorz is behind it'),
(24,209,0,'Zul\'Farrak','-',12,'boss','Chief Ukorz Sandscalp',7267,1727.5,1017.3,54.9,'with Ruuzlu'),
(24,209,0,'Zul\'Farrak','-',13,'optional','Hydromancer Velratha',7795,1698.2,1210.7,9.4,''),
(24,209,0,'Zul\'Farrak','-',14,'optional','Gahz\'rilla',NULL,NULL,NULL,NULL,'Mallet summon');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (6,24,164) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 46;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
