<?php
// LOCAL TEST HARNESS ONLY. Never deploy this file to the website.
$database = new PDO('sqlite:' . getenv('MOVEMENT_TEST_DB'));
$database->setAttribute(PDO::ATTR_ERRMODE, PDO::ERRMODE_EXCEPTION);
function db() { global $database; return $database; }
function q($sql, $args = []) { $stmt = db()->prepare($sql); $stmt->execute($args); return $stmt; }
function one($sql, $args = []) { return q($sql, $args)->fetch(PDO::FETCH_ASSOC); }
function all($sql, $args = []) { return q($sql, $args)->fetchAll(PDO::FETCH_ASSOC); }
function scalar($sql, $args = []) { return q($sql, $args)->fetchColumn(); }
function now_ms() { return (int)(microtime(true) * 1000); }
function cloud_json($value, $status = 200) {
  http_response_code($status); header('Content-Type: application/json'); echo json_encode($value); exit;
}
function cloud_auth_user() {
  $header = $_SERVER['HTTP_AUTHORIZATION'] ?? '';
  if (!preg_match('/^Bearer fixture-([1-4])$/D', $header, $m)) return null;
  return one('SELECT * FROM users WHERE id=?', [(int)$m[1]]);
}
function menu_eval_access($user) { return ['ok' => !$user['banned'] && !$user['expired']]; }
$routes = [];
function route($method, $path, $handler) { global $routes; $routes[$method . ' ' . $path] = $handler; }
require __DIR__ . '/../deployment/amphs-movement-server/inc/routes_movement.php';
$handler = $routes[$_SERVER['REQUEST_METHOD'] . ' ' . parse_url($_SERVER['REQUEST_URI'], PHP_URL_PATH)] ?? null;
if ($handler) $handler(); else http_response_code(404);
