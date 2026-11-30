# Store Catalog Service

Microservicio de tiendas de Mirage en C++17 con Drogon. Administra tiendas, productos por SKU, claves de integración y QR de exhibición y adquisición. Usa el IAM existente para validar sesiones de usuario. Digital Closet guarda cada prenda importada y su foto en el armario del usuario.

## Ejecutar en Windows

Desde el terminal de desarrollo x64 de Visual Studio:

```powershell
cmake --preset x64-debug -DCMAKE_TOOLCHAIN_FILE=C:/dev/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build --preset x64-debug
ctest --preset x64-debug
./run.ps1
```

Requiere Ninja y Drogon con los componentes `orm` y `postgres` de vcpkg. `GET http://127.0.0.1:8086/health` comprueba el acceso al esquema. Desde la raíz de Mirage, `./run-local-stack.ps1 -WithStores -OpenApp` habilita el servicio en el stack local. El Gateway usa `GATEWAY_STORE_ORIGIN` y `GATEWAY_STORE_TIMEOUT`.

## Bases y configuración

La base de desarrollo es `mirage_store_catalog`, en la rama `development` del [proyecto Neon](https://console.neon.tech/app/projects/broad-shadow-24985346). El rol de ejecución es `store_catalog_app`. `STORE_CATALOG_DATABASE_URL` usa el endpoint con pool. Para replicar el esquema en otra rama, crea antes el rol de aplicación y ejecuta `migrations/001_store_catalog.sql` como propietario mediante una conexión directa y una transacción.

Mantén las variables de `.env.example` en un archivo `.env` local o en el gestor de secretos del entorno. `STORE_QR_SIGNING_KEY` y `STORE_CLOSET_IMPORT_KEY` son dos secretos diferentes de 32 bytes representados en hexadecimal. Conserva el primero entre despliegues para que los QR impresos sigan funcionando. El segundo y `CATALOG_IMAGE_ORIGIN` se comparten con Digital Closet.

Aplica `digital-closet-service/supabase/migrations/20261130120000_catalog_import.sql` sobre **la base Supabase de Digital Closet** antes de usar el canje. El canje llama a una ruta interna mediante la clave compartida y la sesión de usuario. Cada adquisición reserva el código para el primer usuario autenticado y guarda una copia de los atributos de la prenda. Un reintento del mismo usuario conserva el ID de la prenda. Un QR de exhibición puede guardarse una vez por usuario y producto.

Las fotos opcionales deben pertenecer al CDN HTTPS aprobado y estar en JPEG o PNG de hasta 5 MB. Digital Closet copia la imagen a su almacenamiento privado. Una caída durante la copia deja el canje reservado para que el mismo comprador lo reintente.

## API

En Flutter, abre **My Closet → My Store** con la cuenta dueña. Elige o crea una
tienda, completa SKU, nombre, descripción y categoría, y selecciona una foto
JPEG o PNG de hasta 5 MB. Después de publicar puedes generar el QR de exhibición.

Para habilitar las fotos, aplica la migración `20261130130000_catalog_images.sql`
al proyecto Supabase del armario. Configura `STORE_CATALOG_STORAGE_URL` con el
origen HTTPS de ese proyecto en Tiendas y Digital Closet, y
`STORE_CATALOG_STORAGE_SECRET_KEY` solo en Tiendas con la clave de servidor de
ese proyecto. Las fotos comerciales son públicas una vez subidas. El bucket
`catalog-images` reserva la subida al backend.

Usa `Authorization: Bearer <token>` con el token de IAM o con la clave de integración, según la operación. La clave se muestra una vez y puede tener permiso de catálogo, emisión de QR o ambos.

| Método y ruta | Acceso | Cuerpo |
| --- | --- | --- |
| `POST /api/v1/stores` | Sesión IAM | `name`, `external_url` opcional |
| `PUT /api/v1/stores/{storeId}` | Dueño | `name`, `external_url` opcional |
| `GET /api/v1/stores/{storeId}/catalog` | Público | `cursor` opcional en la consulta |
| `PUT /api/v1/stores/{storeId}/catalog/by-sku/{sku}` | Dueño o clave de catálogo | `name`, `description`, `category`, `color`, `size`, `image_url`, `external_url`. Los últimos cuatro campos son opcionales. |
| `DELETE /api/v1/catalog/{itemId}` | Dueño o clave de catálogo | Retira el producto |
| `POST /api/v1/stores/{storeId}/api-keys` | Dueño | `label`, `catalog_write`, `qr_issue`. Ambos permisos se habilitan por defecto. |
| `DELETE /api/v1/stores/{storeId}/api-keys/{keyId}` | Dueño | Revoca la clave |
| `POST /api/v1/catalog/{itemId}/qr` | Dueño o clave de emisión | `{"kind":"EXHIBITION"}` o `{"kind":"ACQUISITION","sale_unit_ref":"ticket-15:linea-2:unidad-1"}` |
| `GET /api/v1/qr/{code}` | Público | Devuelve el producto de exhibición |
| `POST /api/v1/catalog/{itemId}/wardrobe` | Sesión IAM | Guarda la referencia comercial |
| `POST /api/v1/qr/redeem` | Sesión IAM | `{"code":"a_..."}` |

La emisión devuelve `code`, `payload` y `qr_svg`. Guarda `qr_svg` como archivo SVG para imprimirlo o pega el valor de `payload` en **My Closet → Scan store QR** para probar con el escritorio. Una venta se identifica mediante una referencia estable por unidad dentro de la tienda. Reenviar la misma referencia y producto devuelve el mismo QR. Un consumidor escanea desde la app con la sesión iniciada.

La landing sigue manejando las solicitudes de alianza mediante su propio flujo de n8n y Discord.
