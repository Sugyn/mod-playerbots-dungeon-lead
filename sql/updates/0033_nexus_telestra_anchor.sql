-- The Nexus: the third path anchor between Telestra and Anomalus lies on the walkway polygon (z -15) instead of far under it. The leader stands there after the leg from the second anchor, so the row is reached at once; the point off the mesh (path type INCOMPLETE FARFROMPOLY_END) held the party at the row for the whole stuck timeout before it was skipped.
-- Replaces the routes of The Nexus (normal and heroic).
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(225,576,0,'The Nexus','-',2,'optional','Mage Hunter Ascendant',26727,365.0,151.3,-34.6,'patrol of 3 at the west end of the Commander hall'),
(225,576,0,'The Nexus','-',3,'optional','Mage Hunter Ascendant',26727,483.9,151.6,-34.4,'patrol of 3 at the east end of the Commander hall'),
(225,576,0,'The Nexus','-',4,'optional','Mage Hunter Ascendant',26727,554.1,116.7,-16.6,'group of 3 before Telestra'),
(225,576,0,'The Nexus','-',5,'optional','Mage Hunter Initiate',26728,548.2,60.3,-16.7,'group of 3 on the Telestra platform; its units shoot or pull the party on the way down to the lower ramp'),
(225,576,0,'The Nexus','-',6,'optional','Mage Hunter Ascendant',26727,520.8,84.9,-16.0,'group of 4 next to Telestra'),
(225,576,0,'The Nexus','-',7,'boss','Grand Magus Telestra',26731,494.7,89.1,-16,''),
(225,576,0,'The Nexus','-',8,'optional','Path Telestra to Anomalus 1',1,522.9,48.6,-50.5,'path anchor on the lower ramp; navmesh route from Telestra to Anomalus is 74 polygons long (offline A* on mmtile polygons)'),
(225,576,0,'The Nexus','-',9,'optional','Path Telestra to Anomalus 2',1,512.0,34.7,-50.6,'path anchor on the lower ramp; navmesh route from Telestra to Anomalus is 74 polygons long (offline A* on mmtile polygons)'),
(225,576,0,'The Nexus','-',10,'optional','Path Telestra to Anomalus 3',1,541.0,-32.0,-15.0,'path anchor; top of the lower ramp on the walkway polygon (z -15; a point under it is off the mesh); without it the path from anchor 2 to the Azure group ends in a straight line through empty space'),
(225,576,0,'The Nexus','-',11,'optional','Azure Enforcer',26734,632.9,-24.3,-5.9,'group of 8 in the central hall'),
(225,576,0,'The Nexus','-',12,'boss','Anomalus',26763,637.7,-289.1,-9.1,'first=26918'),
(225,576,0,'The Nexus','-',13,'optional','Path Anomalus to Ormorok 1',1,652.1,-215.5,-15.0,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(225,576,0,'The Nexus','-',14,'optional','Path Anomalus to Ormorok 2',1,543.2,-202.2,-21.0,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(225,576,0,'The Nexus','-',15,'optional','Path Anomalus to Ormorok 3',1,429.0,-219.8,-14.0,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(225,576,0,'The Nexus','-',16,'optional','Path Anomalus to Ormorok 4',1,332.6,-267.5,-14.4,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(225,576,0,'The Nexus','-',17,'boss','Ormorok the Tree-Shaper',26794,265,-225.4,-9,''),
(225,576,0,'The Nexus','-',18,'use','Telestra\'s Containment Sphere',188526,281.923,-25.4521,-16.9398,'selectable once Telestra is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(225,576,0,'The Nexus','-',19,'use','Ormorok\'s Containment Sphere',188528,281.783,15.2074,-16.621,'selectable once Ormorok is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(225,576,0,'The Nexus','-',20,'use','Anomalus\' Containment Sphere',188527,322.153,14.6832,-16.8019,'selectable once Anomalus is dead; the last of the three that frees Keristrasza; confirm=state'),
(225,576,0,'The Nexus','-',21,'boss','Keristrasza',26723,301.5,-5.5,-15.5,'attackable only after the three spheres are used');
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(226,576,1,'The Nexus','-',1,'optional','Mage Hunter Ascendant',26727,365.0,151.3,-34.6,'patrol of 3 at the west end of the Commander hall'),
(226,576,1,'The Nexus','-',2,'optional','The Nexus path to the Commander',1,395.0,169.0,-34.9,'path anchor west of the Commander; the groups between the west end and him are pulled on the way here'),
(226,576,1,'The Nexus','-',3,'heroic_only','Commander Stoutbeard',26796,424.5,186.0,-34.9,'heroic only; the Commander of the first hall as a Horde party meets him (an Alliance party meets Commander Kolurg in his place: the next row); stand=404/173.8/-34.9; team=horde'),
(226,576,1,'The Nexus','-',4,'heroic_only','Commander Kolurg',26798,424.5,186.0,-34.9,'heroic only; the same spawn as an Alliance party meets it (the instance script turns Commander Stoutbeard into Commander Kolurg for an Alliance team); a Horde party has no unit of this entry and passes the row at once; stand=404/173.8/-34.9; team=alliance'),
(226,576,1,'The Nexus','-',5,'optional','Mage Hunter Ascendant',26727,483.9,151.6,-34.4,'patrol of 3 at the east end of the Commander hall'),
(226,576,1,'The Nexus','-',6,'optional','Mage Hunter Ascendant',26727,554.1,116.7,-16.6,'group of 3 before Telestra'),
(226,576,1,'The Nexus','-',7,'optional','Mage Hunter Initiate',26728,548.2,60.3,-16.7,'group of 3 on the Telestra platform; its units shoot or pull the party on the way down to the lower ramp'),
(226,576,1,'The Nexus','-',8,'optional','Mage Hunter Ascendant',26727,520.8,84.9,-16.0,'group of 4 next to Telestra'),
(226,576,1,'The Nexus','-',9,'boss','Grand Magus Telestra',26731,494.7,89.1,-16,''),
(226,576,1,'The Nexus','-',10,'optional','Path Telestra to Anomalus 1',1,522.9,48.6,-50.5,'path anchor on the lower ramp; navmesh route from Telestra to Anomalus is 74 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',11,'optional','Path Telestra to Anomalus 2',1,512.0,34.7,-50.6,'path anchor on the lower ramp; navmesh route from Telestra to Anomalus is 74 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',12,'optional','Path Telestra to Anomalus 3',1,541.0,-32.0,-15.0,'path anchor; top of the lower ramp on the walkway polygon (z -15; a point under it is off the mesh); without it the path from anchor 2 to the Azure group ends in a straight line through empty space'),
(226,576,1,'The Nexus','-',13,'optional','Azure Enforcer',26734,632.9,-24.3,-5.9,'group of 8 in the central hall'),
(226,576,1,'The Nexus','-',14,'boss','Anomalus',26763,637.7,-289.1,-9.1,'first=26918'),
(226,576,1,'The Nexus','-',15,'optional','Path Anomalus to Ormorok 1',1,652.1,-215.5,-15.0,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',16,'optional','Path Anomalus to Ormorok 2',1,543.2,-202.2,-21.0,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',17,'optional','Path Anomalus to Ormorok 3',1,429.0,-219.8,-14.0,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',18,'optional','Path Anomalus to Ormorok 4',1,332.6,-267.5,-14.4,'path anchor; navmesh route from Anomalus to Ormorok is 88 polygons long (offline A* on mmtile polygons)'),
(226,576,1,'The Nexus','-',19,'boss','Ormorok the Tree-Shaper',26794,265,-225.4,-9,''),
(226,576,1,'The Nexus','-',20,'use','Telestra\'s Containment Sphere',188526,281.923,-25.4521,-16.9398,'selectable once Telestra is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(226,576,1,'The Nexus','-',21,'use','Ormorok\'s Containment Sphere',188528,281.783,15.2074,-16.621,'selectable once Ormorok is dead; frees Keristrasza together with the other two spheres; confirm=state'),
(226,576,1,'The Nexus','-',22,'use','Anomalus\' Containment Sphere',188527,322.153,14.6832,-16.8019,'selectable once Anomalus is dead; the last of the three that frees Keristrasza; confirm=state'),
(226,576,1,'The Nexus','-',23,'boss','Keristrasza',26723,301.5,-5.5,-15.5,'attackable only after the three spheres are used');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (225,226) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 43;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
