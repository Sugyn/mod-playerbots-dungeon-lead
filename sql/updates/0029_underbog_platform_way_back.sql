-- Heroic Underbog: three path anchors lead from the platform where Ghaz'an dies back over the swamp to the land way and Swamplord, so the party does not walk down into the pond
-- Replaces the Underbog route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(186,546,1,'Underbog','-',1,'optional','Underbat',17724,50.7,-44.2,-2.7,'single Underbat on the way to Hungarfen; usually joined by 1 more unit'),
(186,546,1,'Underbog','-',2,'optional','Underbog Lurker',17725,44.2,-106.9,-3.2,'pack of 3 (2 Lurker + Shambler) on the way to Hungarfen'),
(186,546,1,'Underbog','-',3,'optional','Underbog Lurker',17725,49.4,-164.0,-2.8,'pack of 3 (Lurker + Shambler + Underbat) on the way to Hungarfen'),
(186,546,1,'Underbog','-',4,'optional','Bog Giant',17723,10.5,-208.1,-4.5,'single Giant on the way to Hungarfen'),
(186,546,1,'Underbog','-',5,'optional','Underbog Lurker',17725,-51.9,-246.6,-4.5,'pack of 3 (2 Lurker + Shambler) on the way to Hungarfen'),
(186,546,1,'Underbog','-',6,'optional','Bog Giant',17723,-97.9,-348.8,33.0,'pair of 2 (2 Giant) in front of Hungarfen; they stand 33 yd apart and come together (formation) - pulled from the north so that Hungarfen 38 yd from the nearer Giant stays out of the fight'),
(186,546,1,'Underbog','-',7,'boss','Hungarfen',17770,-121.3,-388.6,36.9,''),
(186,546,1,'Underbog','-',8,'optional','Bog Giant',17723,5.8,-382.8,27.1,'single Giant on the way to Ghaz\'an; usually joined by 4 more units'),
(186,546,1,'Underbog','-',9,'optional','Bog Giant',17723,77.6,-384.6,33.3,'single Giant on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',10,'optional','Wrathfin Sentry',17727,148.1,-424.8,48.6,'pack of 2 (2 Sentry) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',11,'optional','Murkblood Tribesman',17728,177.1,-412.5,48.3,'pack of 3 (Healer + Oracle + Tribesman) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',12,'optional','Murkblood Tribesman',17728,182.3,-390.6,48.2,'pack of 3 (2 Tribesman + Oracle) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',13,'optional','Wrathfin Warrior',17735,256.6,-374.5,72.3,'pack of 4 (2 Tribesman + Healer + Warrior) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',14,'optional','Murkblood Tribesman',17728,202.3,-389.2,72.5,'pack of 3 (Healer + Oracle + Tribesman) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',15,'optional','Wrathfin Warrior',17735,163.9,-429.2,72.4,'pack of 4 (2 Oracle + Tribesman + Warrior) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',16,'boss','Ghaz\'an',18105,193.7,-425,43.5,''),
(186,546,1,'Underbog','-',17,'optional','Ghaz\'an platform exit (bridge)',1,213.3,-375.2,50.5,'path bridge: the way from the platform where Ghaz\'an dies to Swamplord leads back by the terrace and the swamp to the land way; the leader walks it only from the platform (near=233/-464/81/70; entry=1 waypoint template that never spawns)'),
(186,546,1,'Underbog','-',18,'optional','Hungarfen road (bridge)',1,-98.4,-305.6,26.8,'path bridge: second leg of the way back from the platform of Ghaz\'an (near=213.3/-375.2/50.5/60; entry=1 waypoint template that never spawns)'),
(186,546,1,'Underbog','-',19,'optional','Swamplord approach (bridge)',1,220.1,-147.8,-0.4,'path bridge: the land way ends here (the navmesh ends) and the walk to Swamplord goes on up the ramp; a path query to Swamplord alone is partial and from the platform ends in the pond (entry=1 waypoint template that never spawns)'),
(186,546,1,'Underbog','-',20,'boss','Swamplord Musel\'ek',17826,288.6,-121.8,29.7,'with Claw'),
(186,546,1,'Underbog','-',21,'boss','The Black Stalker',17882,143.4,9.1,27.6,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=186 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 21;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
