<?php
// Local-only integration harness. Never deploy this file.
$database=new PDO('sqlite:'.getenv('SYNC_TEST_DB'));
$database->setAttribute(PDO::ATTR_ERRMODE,PDO::ERRMODE_EXCEPTION);
function db(){global $database;return $database;}
function q($sql,$args=[]){$q=db()->prepare($sql);$q->execute($args);return $q;}
function one($sql,$args=[]){return q($sql,$args)->fetch(PDO::FETCH_ASSOC);}
function all($sql,$args=[]){return q($sql,$args)->fetchAll(PDO::FETCH_ASSOC);}
function scalar($sql,$args=[]){return q($sql,$args)->fetchColumn();}
function now_ms(){return (int)($_SERVER['HTTP_X_TEST_TIME']??100000);}
$routes=[];
function route($method,$path,$handler){global $routes;$routes[$method.' '.$path]=$handler;}
$site=getenv('SYNC_SITE_ROOT');
require $site.'/inc/routes_menu_api.php';
require $site.'/inc/routes_cloud_api.php';
require $site.'/inc/routes_synchronization.php';
$handler=$routes[$_SERVER['REQUEST_METHOD'].' '.parse_url($_SERVER['REQUEST_URI'],PHP_URL_PATH)]??null;
if($handler)$handler();else http_response_code(404);
