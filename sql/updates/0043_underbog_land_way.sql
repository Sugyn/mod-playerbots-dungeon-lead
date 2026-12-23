-- Underbog: the land way from the platform where Ghaz'an dies to Swamplord Musel'ek, as the heroic route has it. Without it the party jumps off the platform into the water and fights the Underbog Frenzies there.
-- Replaces the Underbog route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(146,546,0,'Underbog','-',1,'boss','Hungarfen',17770,-121.3,-388.6,36.9,''),
(146,546,0,'Underbog','-',2,'boss','Ghaz\'an',18105,193.7,-425,43.5,''),
(146,546,0,'Underbog','-',3,'optional','Ghaz\'an platform exit (bridge)',1,213.3,-375.2,50.5,'path bridge: the way from the platform where Ghaz\'an dies to Swamplord leads back by the terrace and the swamp to the land way; the leader walks it only from the platform (near=233/-464/81/70; entry=1 waypoint template that never spawns)'),
(146,546,0,'Underbog','-',4,'optional','Hungarfen road (bridge)',1,-98.4,-305.6,26.8,'path bridge: second leg of the way back from the platform of Ghaz\'an (near=213.3/-375.2/50.5/60; entry=1 waypoint template that never spawns)'),
(146,546,0,'Underbog','-',5,'optional','Swamplord approach (bridge)',1,220.1,-147.8,-0.4,'path bridge: the land way ends here (the navmesh ends) and the walk to Swamplord goes on up the ramp; a path query to Swamplord alone is partial and from the platform ends in the pond (entry=1 waypoint template that never spawns)'),
(146,546,0,'Underbog','-',6,'boss','Swamplord Musel\'ek',17826,288.6,-121.8,29.7,'with Claw'),
(146,546,0,'Underbog','-',7,'boss','The Black Stalker',17882,143.4,9.1,27.6,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=146 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 7;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
