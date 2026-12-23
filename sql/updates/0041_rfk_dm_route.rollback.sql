-- Rollback of 0041_rfk_dm_route: puts the previous Deadmines and Razorfen Kraul routes back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Deadmines
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(6,36,0,'Deadmines','-',1,'boss','Rhahk\'Zor',644,-192.9,-448.2,54.4,''),
(6,36,0,'Deadmines','-',2,'door','Heavy Door to Sneed\'s Shredder',17153,-262.714,-482.361,49.4353,'no script opens it; the leader opens it by hand before the walk goes through'),
(6,36,0,'Deadmines','-',3,'boss','Sneed\'s Shredder',642,-289.5,-513,49.7,'Sneed pops out after shredder dies (script); encounter=643'),
(6,36,0,'Deadmines','-',4,'door','Heavy Door to the goblin foundry',17154,-242.965,-578.561,51.1366,'no script opens it; the leader opens it by hand before the walk goes through'),
(6,36,0,'Deadmines','-',5,'optional','Goblin Craftsman',1731,-183.2,-564.6,51.2,'goblin foundry: the ramp\'s goblins are pulled one by one before Gilnid, or they join him'),
(6,36,0,'Deadmines','-',6,'optional','Goblin Craftsman',1731,-188.7,-600.5,36.6,'goblin foundry: ramp 2'),
(6,36,0,'Deadmines','-',7,'optional','Goblin Craftsman',1731,-203.3,-602.7,30.4,'goblin foundry: ramp 3'),
(6,36,0,'Deadmines','-',8,'optional','Goblin Engineer',622,-209.0,-590.7,21.0,'goblin foundry: bottom of the ramp'),
(6,36,0,'Deadmines','-',9,'optional','Goblin Craftsman',1731,-209.6,-568.1,21.0,'goblin foundry: floor west'),
(6,36,0,'Deadmines','-',10,'optional','Deadmines path foundry floor',1,-197.3,-571.2,21.3,'path anchor on the foundry floor between the west and the centre groups; the straight way between them crosses the Box of Assorted Parts and passes the smelting pots (their models stop a player)'),
(6,36,0,'Deadmines','-',11,'optional','Goblin Engineer',622,-196.8,-582.3,21.0,'goblin foundry: floor centre'),
(6,36,0,'Deadmines','-',12,'optional','Goblin Engineer',622,-208.0,-546.8,19.3,'goblin foundry: floor north'),
(6,36,0,'Deadmines','-',13,'optional','Goblin Craftsman',1731,-186.9,-553.6,19.3,'goblin foundry: by Gilnid north'),
(6,36,0,'Deadmines','-',14,'optional','Goblin Craftsman',1731,-198.9,-603.8,19.3,'goblin foundry: by Gilnid south'),
(6,36,0,'Deadmines','-',15,'boss','Gilnid',1763,-177.4,-574.5,19.3,''),
(6,36,0,'Deadmines','-',16,'use','Defias Gunpowder',17155,-110.4,-620.3,14.3,'powder keg - opening it brings Defias Taskmasters'),
(6,36,0,'Deadmines','-',17,'use','Defias Cannon',16398,-105.1,-655.7,7.8,'loaded with the gunpowder - blows the Iron Clad Door'),
(6,36,0,'Deadmines','-',18,'optional','Deadmines path Defias Cannon to the Iron Clad Door',1,-103.0,-655.0,7.8,'path anchor on the open floor east of the Defias Cannon; the straight way from the cannon to the Iron Clad Door leads through its model (a player is stopped)'),
(6,36,0,'Deadmines','-',19,'door','Iron door to Ironclad Cove',16397,-100.502,-668.771,7.41049,'Defias Gunpowder on cannon / rogue lockpick'),
(6,36,0,'Deadmines','-',20,'optional','Defias Pirate',657,-98,-716,9,'ship deck: first group (a Pirate; a Squallshaper about 21 yd north joins as an add)'),
(6,36,0,'Deadmines','-',21,'optional','Defias Pirate',657,-82,-727,9,'ship deck: second group (a Pirate and its Companion)'),
(6,36,0,'Deadmines','-',22,'optional','Defias Squallshaper',1732,-47,-729,9,'ship deck: third group (two Squallshapers and a Pirate); the fourth deck group joins it'),
(6,36,0,'Deadmines','-',23,'boss','Mr. Smite',646,-22.8,-797.3,20.4,'stealthed elites first'),
(6,36,0,'Deadmines','-',24,'boss','Captain Greenskin',647,-59.6,-820.1,41.6,'on ship'),
(6,36,0,'Deadmines','-',25,'boss','Edwin VanCleef',639,-87.4,-819.9,39.3,'cabin; adds'),
(6,36,0,'Deadmines','-',26,'optional','Cookie',645,-67.6,-853.7,17.1,'after VanCleef');

-- Razorfen Kraul
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(16,47,0,'Razorfen Kraul','-',1,'boss','Roogug',6168,2143,1581.6,80.4,''),
(16,47,0,'Razorfen Kraul','-',2,'optional','Roogug plateau exit (bridge)',1,2001,1605,82,'path bridge: Roogug\'s plateau reaches Aggem only by a long detour a single path query does not follow; the way runs to this junction at the west corridor and then south round the ramp (entry=1 waypoint template that never spawns)'),
(16,47,0,'Razorfen Kraul','-',3,'optional','Death\'s Head Adept',4516,2064,1460,67,'ramp west end: first pack of the ramp below the west corridor'),
(16,47,0,'Razorfen Kraul','-',4,'optional','Razorfen Groundshaker',4523,2075,1447,67,'ramp'),
(16,47,0,'Razorfen Kraul','-',5,'optional','Death\'s Head Adept',4516,2100,1437,64,'ramp: a patrolling Rotting Agam\'ar joins'),
(16,47,0,'Razorfen Kraul','-',6,'optional','Razorfen Defender',4442,2118,1436,64,'ramp: three Defenders'),
(16,47,0,'Razorfen Kraul','-',7,'optional','Death\'s Head Adept',4516,2133,1461,66,'ramp east end'),
(16,47,0,'Razorfen Kraul','-',8,'optional','Aggem approach (bridge)',1,2159,1502,67,'path bridge: foot of the climb to the upper deck where Aggem Thorncurse stands (entry=1 waypoint template that never spawns)'),
(16,47,0,'Razorfen Kraul','-',9,'boss','Aggem Thorncurse',4424,2082.3,1463.5,73.2,''),
(16,47,0,'Razorfen Kraul','-',10,'boss','Overlord Ramtusk',4420,2203.1,1640.1,85.9,''),
(16,47,0,'Razorfen Kraul','-',11,'boss','Death Speaker Jargba',4428,2146.4,1411.2,74,''),
(16,47,0,'Razorfen Kraul','-',12,'optional','Earthcaller Halmgar',4842,2118.6,1695.3,80.3,'rare'),
(16,47,0,'Razorfen Kraul','-',13,'boss','Agathelos the Raging',4422,1994.4,1976.4,63.3,''),
(16,47,0,'Razorfen Kraul','-',14,'optional','Blind Hunter',4425,2200.8,1978.2,56.7,'rare'),
(16,47,0,'Razorfen Kraul','-',15,'boss','Charlga Razorflank',4421,2190.4,1864.3,79.1,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (6,16) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 41;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
