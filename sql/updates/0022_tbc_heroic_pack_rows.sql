-- Heroic Hellfire Ramparts, Blood Furnace and Underbog: the walks to the bosses get pack rows, so the tank opens each pack that parties meet on the way.
-- Each pack is an optional route step placed before the boss, use or event row it precedes, in the order and on the track of the runs of the normal routes; the normal routes are unchanged.
-- Replaces the heroic routes of Hellfire Ramparts, Blood Furnace, Underbog.
-- The new rows are staged first; the route is replaced in one transaction, and only when every staged row is there,
-- so a load that fails leaves the previous routes in place.
DROP TEMPORARY TABLE IF EXISTS `playerbots_dungeon_route_load`;
CREATE TEMPORARY TABLE `playerbots_dungeon_route_load` LIKE `playerbots_dungeon_route`;
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(188,543,1,'Hellfire Ramparts','-',1,'optional','Bonechewer Hungerer',17259,-1329.6,1667.1,68.7,'pack of 2 (2 Hungerer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',2,'optional','Bonechewer Hungerer',17259,-1286.7,1669.9,68.9,'pack of 2 (2 Hungerer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',3,'optional','Bonechewer Destroyer',17271,-1269.6,1654.0,69.1,'pack of 3 (2 Darkcaster + Destroyer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',4,'optional','Bonechewer Destroyer',17271,-1245.0,1646.4,67.8,'pack of 3 (2 Archer + Destroyer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',5,'optional','Bonechewer Destroyer',17271,-1242.7,1616.5,68.6,'pack of 3 (Archer + Darkcaster + Destroyer) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',6,'optional','Shattered Hand Warhound',17280,-1254.8,1590.8,68.6,'pack of 4 (2 Hungerer + 2 Warhound) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',7,'optional','Bonechewer Ripper',17281,-1265.8,1562.3,68.7,'pack of 4 (3 Scryer + Ripper) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',8,'optional','Bonechewer Destroyer',17271,-1276.8,1537.1,68.6,'pack of 3 (2 Destroyer + Beastmaster) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',9,'optional','Shattered Hand Warhound',17280,-1223.5,1468.3,68.6,'pack of 4 (2 Hungerer + 2 Warhound) on the way to Gargolmar'),
(188,543,1,'Hellfire Ramparts','-',10,'optional','Bonechewer Destroyer',17271,-1184.1,1485.2,68.5,'pack of 3 (2 Darkcaster + Destroyer) on the way to Gargolmar; usually joined by 1 more unit'),
(188,543,1,'Hellfire Ramparts','-',11,'boss','Watchkeeper Gargolmar',17306,-1187.2,1530.5,68.5,''),
(188,543,1,'Hellfire Ramparts','-',12,'optional','Bonechewer Hungerer',17259,-1207.7,1533.9,68.6,'pack of 2 (2 Hungerer) on the way to Vazruden'),
(188,543,1,'Hellfire Ramparts','-',13,'optional','Bonechewer Ripper',17281,-1240.2,1565.0,91.2,'pack of 5 (4 Scryer + Ripper) on the way to Vazruden; linked in one spawn group and cannot be split'),
(188,543,1,'Hellfire Ramparts','-',14,'optional','Bonechewer Destroyer',17271,-1259.3,1597.8,92.1,'pack of 2 (2 Destroyer) on the way to Vazruden'),
(188,543,1,'Hellfire Ramparts','-',15,'optional','Bleeding Hollow Archer',17270,-1270.9,1627.8,91.8,'pack of 3 (2 Archer + Destroyer) on the way to Vazruden; usually joined by 1 more unit'),
(188,543,1,'Hellfire Ramparts','-',16,'optional','Bonechewer Destroyer',17271,-1314.6,1616.0,91.7,'pack of 3 (2 Archer + Destroyer) on the way to Vazruden'),
(188,543,1,'Hellfire Ramparts','-',17,'boss','Vazruden the Herald',17307,-1378.5,1698.2,104.1,'Nazan lands after Vazruden dismounts (script)'),
(188,543,1,'Hellfire Ramparts','-',18,'optional','Bleeding Hollow Darkcaster',17269,-1162.4,1688.9,91.8,'pack of 2 (2 Darkcaster) on the way to Omor'),
(188,543,1,'Hellfire Ramparts','-',19,'boss','Omor the Unscarred',17308,-1122.3,1718.4,89.4,'');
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
INSERT INTO `playerbots_dungeon_route_load` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) VALUES
(186,546,1,'Underbog','-',1,'optional','Underbat',17724,50.7,-44.2,-2.7,'single Underbat on the way to Hungarfen; usually joined by 1 more unit'),
(186,546,1,'Underbog','-',2,'optional','Underbog Lurker',17725,44.2,-106.9,-3.2,'pack of 3 (2 Lurker + Shambler) on the way to Hungarfen'),
(186,546,1,'Underbog','-',3,'optional','Underbog Lurker',17725,49.4,-164.0,-2.8,'pack of 3 (Lurker + Shambler + Underbat) on the way to Hungarfen'),
(186,546,1,'Underbog','-',4,'optional','Bog Giant',17723,10.5,-208.1,-4.5,'single Giant on the way to Hungarfen'),
(186,546,1,'Underbog','-',5,'optional','Underbog Lurker',17725,-51.9,-246.6,-4.5,'pack of 3 (2 Lurker + Shambler) on the way to Hungarfen'),
(186,546,1,'Underbog','-',6,'boss','Hungarfen',17770,-121.3,-388.6,36.9,''),
(186,546,1,'Underbog','-',7,'optional','Bog Giant',17723,5.8,-382.8,27.1,'single Giant on the way to Ghaz\'an; usually joined by 4 more units'),
(186,546,1,'Underbog','-',8,'optional','Bog Giant',17723,77.6,-384.6,33.3,'single Giant on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',9,'optional','Wrathfin Sentry',17727,148.1,-424.8,48.6,'pack of 2 (2 Sentry) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',10,'optional','Murkblood Tribesman',17728,177.1,-412.5,48.3,'pack of 3 (Healer + Oracle + Tribesman) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',11,'optional','Murkblood Tribesman',17728,182.3,-390.6,48.2,'pack of 3 (2 Tribesman + Oracle) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',12,'optional','Wrathfin Warrior',17735,256.6,-374.5,72.3,'pack of 4 (2 Tribesman + Healer + Warrior) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',13,'optional','Murkblood Tribesman',17728,202.3,-389.2,72.5,'pack of 3 (Healer + Oracle + Tribesman) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',14,'optional','Wrathfin Warrior',17735,163.9,-429.2,72.4,'pack of 4 (2 Oracle + Tribesman + Warrior) on the way to Ghaz\'an'),
(186,546,1,'Underbog','-',15,'boss','Ghaz\'an',18105,193.7,-425,43.5,''),
(186,546,1,'Underbog','-',16,'boss','Swamplord Musel\'ek',17826,288.6,-121.8,29.7,'with Claw'),
(186,546,1,'Underbog','-',17,'boss','The Black Stalker',17882,143.4,9.1,27.6,'');
START TRANSACTION;
DELETE FROM `playerbots_dungeon_route` WHERE `lfg_id` IN (186,187,188) AND (SELECT COUNT(*) FROM `playerbots_dungeon_route_load`) = 59;
INSERT INTO `playerbots_dungeon_route` (`lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note`) SELECT `lfg_id`,`map_id`,`difficulty`,`name`,`wing`,`step`,`kind`,`boss`,`entry`,`x`,`y`,`z`,`note` FROM `playerbots_dungeon_route_load` ORDER BY `id`;
COMMIT;
DROP TEMPORARY TABLE `playerbots_dungeon_route_load`;
