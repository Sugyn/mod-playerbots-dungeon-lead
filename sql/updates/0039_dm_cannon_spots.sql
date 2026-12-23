-- Deadmines: the use spots of the Defias Gunpowder and the Defias Cannon lie outside the models of the objects, and a path anchor leads from the cannon to the Iron Clad Door around its model. The spots were inside the keg and inside the cannon, and the way from the cannon to the door ran through the cannon; a player cannot stand there or walk through, a bot can. The new spots are 5.0 and 4.7 yards from the objects, within the reach of a use.
-- Replaces the Deadmines route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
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
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=6 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 26;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
