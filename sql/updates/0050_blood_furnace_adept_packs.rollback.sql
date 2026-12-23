-- Rollback of 0050_blood_furnace_adept_packs: puts the previous Blood Furnace route back.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
-- Blood Furnace
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(187,542,1,'Blood Furnace','-',1,'optional','Laughing Skull Enforcer',17370,-4.1,-56.8,-41.3,'pack of 2 (2 Enforcer) on the way to the Maker'),
(187,542,1,'Blood Furnace','-',2,'optional','Hellfire Imp',17477,8.9,-85.1,-41.3,'pack of 3 (2 Adept + Imp) on the way to the Maker'),
(187,542,1,'Blood Furnace','-',3,'optional','Laughing Skull Enforcer',17370,49.2,-75.6,-40.2,'pack of 2 (2 Enforcer) on the way to the Maker'),
(187,542,1,'Blood Furnace','-',4,'optional','Laughing Skull Enforcer',17370,194.3,-78.7,9.7,'pack of 2 (2 Enforcer) on the way to the Maker'),
(187,542,1,'Blood Furnace','-',5,'optional','Shadowmoon Adept',17397,228.0,-74.7,9.6,'pack of 7 (4 Adept + 2 Imp + Warlock) on the way to the Maker; 3 spawn groups that always pull together; usually joined by 3 more units'),
(187,542,1,'Blood Furnace','-',6,'optional','Laughing Skull Enforcer',17370,258.5,-30.4,7.0,'pack of 2 (Enforcer + Legionnaire) on the way to the Maker'),
(187,542,1,'Blood Furnace','-',7,'optional','Laughing Skull Legionnaire',17626,279.7,1.4,8.1,'pack of 2 (Enforcer + Legionnaire) on the way to the Maker'),
(187,542,1,'Blood Furnace','-',8,'optional','Shadowmoon Adept',17397,317.2,8.7,9.6,'pack of 3 (2 Adept + Summoner) on the way to the Maker; usually joined by 1 more unit'),
(187,542,1,'Blood Furnace','-',9,'optional','Laughing Skull Enforcer',17370,323.2,28.6,9.6,'pack of 2 (2 Enforcer) on the way to the Maker'),
(187,542,1,'Blood Furnace','-',10,'optional','Shadowmoon Warlock',17371,331.3,69.8,9.6,'pack of 2 (Technician + Warlock) on the way to the Maker; usually joined by 2 more units'),
(187,542,1,'Blood Furnace','-',11,'boss','The Maker',17381,327.2,137.8,9.6,''),
(187,542,1,'Blood Furnace','-',12,'optional','Shadowmoon Technician',17414,448.4,190.8,9.6,'single Technician on the way to the cell door lever'),
(187,542,1,'Blood Furnace','-',13,'optional','Shadowmoon Technician',17414,458.1,92.7,9.6,'pack of 3 (2 Technician + Summoner) on the way to the cell door lever'),
(187,542,1,'Blood Furnace','-',14,'optional','Shadowmoon Technician',17414,479.9,98.3,9.6,'pack of 3 (3 Technician) on the way to the cell door lever'),
(187,542,1,'Blood Furnace','-',15,'optional','Shadowmoon Warlock',17371,472.7,59.4,9.6,'pack of 3 (2 Technician + Warlock) on the way to the cell door lever'),
(187,542,1,'Blood Furnace','-',16,'optional','Shadowmoon Warlock',17371,442.2,57.0,9.6,'pack of 3 (2 Warlock + Technician) on the way to the cell door lever'),
(187,542,1,'Blood Furnace','-',17,'use','Cell Door Lever',181982,456.555,54.3522,9.61573,'starts the cell waves; Broggok is passive and immune until the fourth cell is cleared'),
(187,542,1,'Blood Furnace','-',18,'event','Broggok',17380,455.3,-1.8,9.6,'the waves start at the lever one step before and are not modeled; the rear door opens after the fourth cell'),
(187,542,1,'Blood Furnace','-',19,'optional','Felguard Brute',18894,455.6,-79.1,9.6,'pack of 2 (2 Brute) after Broggok on the way to Keli\'dan'),
(187,542,1,'Blood Furnace','-',20,'optional','Shadowmoon Warlock',17371,424.7,-83.9,9.6,'pack of 8 (7 Imp + Warlock) after Broggok on the way to Keli\'dan; linked in one spawn group and cannot be split'),
(187,542,1,'Blood Furnace','-',21,'optional','Felguard Annihilator',17400,355.3,-163.5,-25.5,'pack of 2 (2 Annihilator) after Broggok on the way to Keli\'dan'),
(187,542,1,'Blood Furnace','-',22,'optional','Shadowmoon Warlock',17371,312.4,-174.9,-25.5,'pack of 3 (2 Annihilator + Warlock) after Broggok on the way to Keli\'dan'),
(187,542,1,'Blood Furnace','-',23,'boss','Keli\'dan the Breaker',17377,326.5,-86,-24.6,'channelers first');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id`=187 AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 23;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
