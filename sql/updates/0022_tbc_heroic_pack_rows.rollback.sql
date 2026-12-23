-- Rollback of 0022_tbc_heroic_pack_rows: puts the previous heroic routes of Hellfire Ramparts, Blood Furnace, Underbog back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(188,543,1,'Hellfire Ramparts','-',1,'boss','Watchkeeper Gargolmar',17306,-1187.2,1530.5,68.5,''),
(188,543,1,'Hellfire Ramparts','-',2,'boss','Vazruden the Herald',17307,-1378.5,1698.2,104.1,'Nazan lands after Vazruden dismounts (script)'),
(188,543,1,'Hellfire Ramparts','-',3,'boss','Omor the Unscarred',17308,-1122.3,1718.4,89.4,'');
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(187,542,1,'Blood Furnace','-',1,'boss','The Maker',17381,327.2,137.8,9.6,''),
(187,542,1,'Blood Furnace','-',2,'use','Cell Door Lever',181982,456.555,54.3522,9.61573,'starts the cell waves; Broggok is passive and immune until the fourth cell is cleared'),
(187,542,1,'Blood Furnace','-',3,'event','Broggok',17380,455.3,-1.8,9.6,'the waves start at the lever one step before and are not modeled; the rear door opens after the fourth cell'),
(187,542,1,'Blood Furnace','-',4,'boss','Keli\'dan the Breaker',17377,326.5,-86,-24.6,'channelers first');
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(186,546,1,'Underbog','-',1,'boss','Hungarfen',17770,-121.3,-388.6,36.9,''),
(186,546,1,'Underbog','-',2,'boss','Ghaz\'an',18105,193.7,-425,43.5,''),
(186,546,1,'Underbog','-',3,'boss','Swamplord Musel\'ek',17826,288.6,-121.8,29.7,'with Claw'),
(186,546,1,'Underbog','-',4,'boss','The Black Stalker',17882,143.4,9.1,27.6,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (186,187,188) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 11;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
