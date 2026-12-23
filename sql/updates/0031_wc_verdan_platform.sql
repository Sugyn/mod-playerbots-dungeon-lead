-- Wailing Caverns: a path anchor on Verdan's platform after his row, so that the climb is walked also when Verdan is already dead
-- Replaces the Wailing Caverns route.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(1,43,0,'Wailing Caverns','-',1,'boss','Lady Anacondra',3671,-67.8,122.6,-92.8,'Screaming Gully'),
(1,43,0,'Wailing Caverns','-',2,'optional','Kresh',3653,-64.4,319.1,-106.7,'river turtle'),
(1,43,0,'Wailing Caverns','-',3,'optional','Cobrahn approach (bridge)',1,-104.533,427.733,-99.2298,'path bridge: the direct Kresh->Cobrahn path ends here; Cobrahn is reachable from here (entry=1 waypoint template that never spawns)'),
(1,43,0,'Wailing Caverns','-',4,'boss','Lord Cobrahn',3669,-151.1,414.4,-72.6,'Fanglord 1/4. Dead end: no direct path from here to Verdan/Serpentis/Pythas/Skum/Naralex - return via the step 3 bridge'),
(1,43,0,'Wailing Caverns','-',5,'optional','Cobrahn return (bridge)',1,-104.533,427.733,-99.2298,'same point as step 3 (return leg) - no direct path Cobrahn->Verdan'),
(1,43,0,'Wailing Caverns','-',6,'optional','Verdan approach (bridge)',1,-55.7333,67.4667,-85.9882,'path bridge hub (also reached from Kresh/Naralex directly); Verdan\'s platform lies 55 yd above it and the navmesh does not link them - the way up is the steep slope straight ahead'),
(1,43,0,'Wailing Caverns','-',7,'optional','Verdan the Everliving',5775,-81.9,32.3,-31,'Fanglord 2/4. The platform is not linked to the hub or to the entrance on the navmesh: a path from either ends at the hub'),
(1,43,0,'Wailing Caverns','-',8,'optional','Verdan platform (bridge)',1,-79.4,35.5,-32.4,'path bridge: Verdan\'s platform; the navmesh does not link it to the hub - the climb is walked here also when Verdan is already dead or after a wipe; the way on to Serpentis starts here (entry=1 waypoint template that never spawns)'),
(1,43,0,'Wailing Caverns','-',9,'boss','Lord Serpentis',3673,-120.2,-24.6,-28.6,'Fanglord 3/4. Reachable directly from Verdan'),
(1,43,0,'Wailing Caverns','-',10,'optional','Pythas approach (bridge)',1,-101.333,-42.6667,-22.0857,'path bridge: the direct Serpentis->Pythas path ends here; Pythas is reachable from here'),
(1,43,0,'Wailing Caverns','-',11,'optional','Pythas lower path (bridge)',1,-38,-41,-65,'lower level path towards Lord Pythas'),
(1,43,0,'Wailing Caverns','-',12,'boss','Lord Pythas',3670,36.8,-241.1,-79.5,'Fanglord 4/4 - all 4 Fanglords dead after this Naralex escort can spawn.'),
(1,43,0,'Wailing Caverns','-',13,'optional','Skum',3674,-285.6,-313,-69.2,'reachable directly from Pythas; dead end - the route ends here'),
(1,43,0,'Wailing Caverns','-',14,'skip','Disciple of Naralex',NULL,NULL,NULL,NULL,'Naralex escort: the Disciple of Naralex starts it once the four Fanglords are dead and it spawns Mutanus; unsupported: no step talks to him or follows the escort'),
(1,43,0,'Wailing Caverns','-',15,'event','Mutanus the Devourer',3654,NULL,NULL,NULL,'script-spawned by escort');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=1 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 15;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
