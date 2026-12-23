-- Rollback of 0043_underbog_land_way: puts the previous Underbog route back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(146,546,0,'Underbog','-',1,'boss','Hungarfen',17770,-121.3,-388.6,36.9,''),
(146,546,0,'Underbog','-',2,'boss','Ghaz\'an',18105,193.7,-425,43.5,''),
(146,546,0,'Underbog','-',3,'boss','Swamplord Musel\'ek',17826,288.6,-121.8,29.7,'with Claw'),
(146,546,0,'Underbog','-',4,'boss','The Black Stalker',17882,143.4,9.1,27.6,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=146 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 4;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
