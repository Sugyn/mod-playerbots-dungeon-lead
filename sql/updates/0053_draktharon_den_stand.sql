-- The near group of the den in Drak'Tharon Keep is pulled from six yards further back in the corridor, out of reach of the patrolling Belcher
-- Replaces the Drak'Tharon Keep and Drak'Tharon Keep routes.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Drak'Tharon Keep
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(214,600,0,'Drak\'Tharon Keep','-',1,'optional','Drak\'Tharon Keep path to den',1,-360.5,-608.3,2.5,'path anchor in the lower corridor and 55 yd from the near den group; the leader\'s own pulls do not reach the den from here'),
(214,600,0,'Drak\'Tharon Keep','-',2,'event','Ghoul Tormentor',26621,-320.5,-645.0,11.0,'den near group: two Ghoul Tormentors with a Ghoul and a patrolling Belcher; pulled from range from inside the corridor, out of reach of the Belcher\'s way (an event row: a pull that cannot be made leaves the group to the next row); stand=-344/-628/11.3'),
(214,600,0,'Drak\'Tharon Keep','-',3,'required','Ghoul Tormentor',26621,-329.3,-658.4,11.0,'den far group: Tormentors with a Ghoul/Soulmage/Warrior and a patrolling Belcher; pulled after the near group'),
(214,600,0,'Drak\'Tharon Keep','-',4,'optional','Ghoul Tormentor',26621,-307.0,-667.6,10.5,'den east group of 3, 18 yd from the path to Trollgore'),
(214,600,0,'Drak\'Tharon Keep','-',5,'boss','Trollgore',26630,-266.2,-660.1,26.5,''),
(214,600,0,'Drak\'Tharon Keep','-',6,'event','Novos the Summoner',26631,-379.3,-737.7,27.3,'waves; stand=-379/-765/28.5'),
(214,600,0,'Drak\'Tharon Keep','-',7,'boss','King Dred',27483,-544.9,-697,30.3,''),
(214,600,0,'Drak\'Tharon Keep','-',8,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 1',1,-511.0,-720.0,30.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',9,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 2',1,-479.0,-666.0,55.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',10,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 3',1,-475.0,-616.0,73.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',11,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 4',1,-404.0,-606.0,72.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',12,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 5',1,-306.0,-622.0,72.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',13,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 6',1,-298.0,-671.0,98.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',14,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 7',1,-276.0,-714.0,102.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',15,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 8',1,-247.0,-736.0,116.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(214,600,0,'Drak\'Tharon Keep','-',16,'boss','The Prophet Tharon\'ja',26632,-236.8,-675.4,131.9,'');

-- Drak'Tharon Keep
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(215,600,1,'Drak\'Tharon Keep','-',1,'optional','Drak\'Tharon Keep path to den',1,-360.5,-608.3,2.5,'path anchor in the lower corridor and 55 yd from the near den group; the leader\'s own pulls do not reach the den from here'),
(215,600,1,'Drak\'Tharon Keep','-',2,'event','Ghoul Tormentor',26621,-320.5,-645.0,11.0,'den near group: two Ghoul Tormentors with a Ghoul and a patrolling Belcher; pulled from range from inside the corridor, out of reach of the Belcher\'s way (an event row: a pull that cannot be made leaves the group to the next row); stand=-344/-628/11.3'),
(215,600,1,'Drak\'Tharon Keep','-',3,'required','Ghoul Tormentor',26621,-329.3,-658.4,11.0,'den far group: Tormentors with a Ghoul/Soulmage/Warrior and a patrolling Belcher; pulled after the near group'),
(215,600,1,'Drak\'Tharon Keep','-',4,'optional','Ghoul Tormentor',26621,-307.0,-667.6,10.5,'den east group of 3, 18 yd from the path to Trollgore'),
(215,600,1,'Drak\'Tharon Keep','-',5,'boss','Trollgore',26630,-266.2,-660.1,26.5,''),
(215,600,1,'Drak\'Tharon Keep','-',6,'event','Novos the Summoner',26631,-379.3,-737.7,27.3,'waves; stand=-379/-765/28.5'),
(215,600,1,'Drak\'Tharon Keep','-',7,'boss','King Dred',27483,-544.9,-697,30.3,''),
(215,600,1,'Drak\'Tharon Keep','-',8,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 1',1,-511.0,-720.0,30.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',9,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 2',1,-479.0,-666.0,55.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',10,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 3',1,-475.0,-616.0,73.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',11,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 4',1,-404.0,-606.0,72.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',12,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 5',1,-306.0,-622.0,72.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',13,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 6',1,-298.0,-671.0,98.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',14,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 7',1,-276.0,-714.0,102.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',15,'optional','Drak\'Tharon Keep path Dred to Tharon\'ja 8',1,-247.0,-736.0,116.0,'path anchor; navmesh route from King Dred to Tharon\'ja is 722 yd and 68 polygons long (offline A* on mmtile polygons)'),
(215,600,1,'Drak\'Tharon Keep','-',16,'boss','The Prophet Tharon\'ja',26632,-236.8,-675.4,131.9,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (214,215) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 32;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
