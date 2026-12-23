-- Rollback of 0057_azjol_nerub_crusher_groups: puts the previous Azjol-Nerub and Azjol-Nerub routes back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Azjol-Nerub
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(204,601,0,'Azjol-Nerub','-',1,'required','Anub\'ar Warrior',28732,541.3,701.8,776.9,'corridor group of 3 (Warrior/Skirmisher/Webspinner) north of the Krik\'thir room'),
(204,601,0,'Azjol-Nerub','-',2,'required','Watcher Silthik',28731,543.8,665.1,776.2,'group of 3 with a Skirmisher and a Shadowcaster; first of the three watcher groups before Krik\'thir; stand=549.8/691.1/775.7'),
(204,601,0,'Azjol-Nerub','-',3,'required','Watcher Gashra',28730,526.7,663.6,775.8,'group of 3 with a Skirmisher and a Warrior; second of the three watcher groups before Krik\'thir; stand=537/688/775.9'),
(204,601,0,'Azjol-Nerub','-',4,'required','Watcher Narjil',28729,511.8,666.5,776.3,'group of 3 with a Shadowcaster and a Warrior; third of the three watcher groups before Krik\'thir; stand=527.8/688.5/776.0'),
(204,601,0,'Azjol-Nerub','-',5,'boss','Krik\'thir the Gatewatcher',28684,529.6,646.2,777.4,'watchers Gashra/Narjil/Silthik first'),
(204,601,0,'Azjol-Nerub','-',6,'optional','Azjol-Nerub path Krik\'thir to Hadronox 1',1,529.0,611.0,778.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(204,601,0,'Azjol-Nerub','-',7,'optional','Azjol-Nerub path Krik\'thir to Hadronox 2',1,531.0,551.0,770.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(204,601,0,'Azjol-Nerub','-',8,'optional','Azjol-Nerub path Krik\'thir to Hadronox 3',1,542.0,500.0,754.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(204,601,0,'Azjol-Nerub','-',9,'optional','Azjol-Nerub path Krik\'thir to Hadronox 4',1,587.0,573.0,726.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(204,601,0,'Azjol-Nerub','-',10,'optional','Azjol-Nerub path Krik\'thir to Hadronox 5',1,612.0,532.0,704.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(204,601,0,'Azjol-Nerub','-',11,'optional','Azjol-Nerub path Krik\'thir to Hadronox 6',1,561.0,543.0,686.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(204,601,0,'Azjol-Nerub','-',12,'optional','Hadronox',28921,522.5,544.9,674.7,'web climb'),
(204,601,0,'Azjol-Nerub','-',13,'optional','Azjol-Nerub jump Hadronox to Anub\'arak',1,525.0,553.0,645.6,'authored jump into the lake below; the party gathers here and goes down one after another; drop=530/553/288.5'),
(204,601,0,'Azjol-Nerub','-',14,'boss','Anub\'arak',29120,551,248.3,224,'');

-- Azjol-Nerub
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(241,601,1,'Azjol-Nerub','-',1,'required','Anub\'ar Warrior',28732,541.3,701.8,776.9,'corridor group of 3 (Warrior/Skirmisher/Webspinner) north of the Krik\'thir room'),
(241,601,1,'Azjol-Nerub','-',2,'required','Watcher Silthik',28731,543.8,665.1,776.2,'group of 3 with a Skirmisher and a Shadowcaster; first of the three watcher groups before Krik\'thir; stand=549.8/691.1/775.7'),
(241,601,1,'Azjol-Nerub','-',3,'required','Watcher Gashra',28730,526.7,663.6,775.8,'group of 3 with a Skirmisher and a Warrior; second of the three watcher groups before Krik\'thir; stand=537/688/775.9'),
(241,601,1,'Azjol-Nerub','-',4,'required','Watcher Narjil',28729,511.8,666.5,776.3,'group of 3 with a Shadowcaster and a Warrior; third of the three watcher groups before Krik\'thir; stand=527.8/688.5/776.0'),
(241,601,1,'Azjol-Nerub','-',5,'boss','Krik\'thir the Gatewatcher',28684,529.6,646.2,777.4,'watchers Gashra/Narjil/Silthik first'),
(241,601,1,'Azjol-Nerub','-',6,'optional','Azjol-Nerub path Krik\'thir to Hadronox 1',1,529.0,611.0,778.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(241,601,1,'Azjol-Nerub','-',7,'optional','Azjol-Nerub path Krik\'thir to Hadronox 2',1,531.0,551.0,770.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(241,601,1,'Azjol-Nerub','-',8,'optional','Azjol-Nerub path Krik\'thir to Hadronox 3',1,542.0,500.0,754.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(241,601,1,'Azjol-Nerub','-',9,'optional','Azjol-Nerub path Krik\'thir to Hadronox 4',1,587.0,573.0,726.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(241,601,1,'Azjol-Nerub','-',10,'optional','Azjol-Nerub path Krik\'thir to Hadronox 5',1,612.0,532.0,704.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(241,601,1,'Azjol-Nerub','-',11,'optional','Azjol-Nerub path Krik\'thir to Hadronox 6',1,561.0,543.0,686.0,'path anchor; navmesh route from Krik\'thir to Hadronox is 592 yd and 59 polygons long (offline A* on mmtile polygons)'),
(241,601,1,'Azjol-Nerub','-',12,'optional','Hadronox',28921,522.5,544.9,674.7,'web climb'),
(241,601,1,'Azjol-Nerub','-',13,'optional','Azjol-Nerub jump Hadronox to Anub\'arak',1,525.0,553.0,645.6,'authored jump into the lake below; the party gathers here and goes down one after another; drop=530/553/288.5'),
(241,601,1,'Azjol-Nerub','-',14,'boss','Anub\'arak',29120,551,248.3,224,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (204,241) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 28;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
