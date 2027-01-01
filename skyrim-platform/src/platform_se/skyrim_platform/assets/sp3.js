(api, sp) => {
  const nodeProcess = require("node:process");

  const compatibilityConfig = {
    staticRenames: { "getplayer": ["getPlayer", "GetPlayer"] },
    uppercaseAliases: ["Spell", "Weapon"],
  };

  // #7763: read each process setting once per load. Keep the first matching
  // position, including gaps, just as findIndex did for each exported name.
  function indexAliases(envName, prefix) {
    const setting = nodeProcess.env[envName];
    if (!setting) return () => null;

    const aliases = new Map();
    setting.split(",").forEach((name, index) => {
      const key = name.toLowerCase();
      if (!aliases.has(key)) aliases.set(key, prefix + index);
    });
    return name => aliases.get(name.toLowerCase());
  }

  function prettifyImpl(name, func) {
    let firstChar = func(name.charAt(0));
    name = name.slice(1);

    const lowerCaseName = name.toLowerCase();
    const upperCaseName = name.toUpperCase();

    if (name === lowerCaseName || name === upperCaseName) {
      name = name.toLowerCase();
    }

    return firstChar + name;
  };

  // Replicates the behavior of the prettify function from TSConverter
  // Except it makes the first character lowercase by default
  function prettify(name) {
    return prettifyImpl(name, ch => ch.toLowerCase());
  };

  function prettifyUpperCase(name) {
    return prettifyImpl(name, ch => ch.toUpperCase());
  };

  function sortClassesByInheritance(classes, baseOf) {
    const sorted = [];
    const visited = new Set();
    const recursionStack = new Set();

    for (const startClass of classes) {
      if (visited.has(startClass)) {
        continue;
      }

      const stack = [startClass];
      recursionStack.add(startClass);

      while (stack.length > 0) {
        const current = stack[stack.length - 1];
        const base = baseOf(current);

        if (base && !visited.has(base)) {
          if (recursionStack.has(base)) {
            throw new Error(`Circular dependency detected: ${current} -> ${base}`);
          }
          stack.push(base);
          recursionStack.add(base);
        } else {
          stack.pop();
          recursionStack.delete(current);
          if (!visited.has(current)) {
            visited.add(current);
            sorted.push(current);
          }
        }
      }
    }

    return sorted;
  }

  // Server-side/gamemode raw objects have desc and type properties
  // Client-side objects have _skyrimPlatform_indexInPool property starting with SP3 Update in 2024
  // In previous version, they were completely native objects, without javascript properties
  const assign = (targetObject, sourceObject) => {
    if (sourceObject._skyrimPlatform_indexInPool !== undefined) {
      targetObject._skyrimPlatform_indexInPool = sourceObject._skyrimPlatform_indexInPool;
    } else if (sourceObject.desc !== undefined) {
      targetObject.desc = sourceObject.desc;
      targetObject.type = sourceObject.type;
    }
  }

  function createSkyrimPlatform(api, sp) {
    if (!sp) {
      sp = {};
    }

    // The class for a type name as Papyrus spells it, or undefined.
    const classFor = (typeName) => {
      if (typeof typeName !== "string" || typeName === "") {
        return undefined;
      }
      const ctor = sp[typeName] || sp[prettifyUpperCase(typeName)];
      return typeof ctor === "function" ? ctor : undefined;
    };

    // Helper: Wraps a raw object with its class prototype
    // Thornswood #9073 (upstream SkyMP 2489): an array of objects (Quest's
    // getAliases, Actor's getFactions) was wrapped as one object of no class
    // and threw "ctor is not a constructor". Each element is wrapped by its
    // own type, or by the array's element type when the platform has no class
    // for its own (a script attached to it). A type with no class at all
    // leaves the object as it came instead of throwing.
    const wrapObject = (obj, fallbackType) => {
      if (obj === null || typeof obj !== "object") {
        return obj;
      }
      if (Array.isArray(obj)) {
        const elementType = obj._sp3ObjectType;
        return obj.map(element => wrapObject(element, elementType));
      }
      const ctor = classFor(obj._sp3ObjectType) || classFor(fallbackType);
      if (!ctor) {
        return obj;
      }
      const resWithClass = Object.create(ctor.prototype);
      assign(resWithClass, obj);
      return resWithClass;
    };

    // Sp3Api::Register passes the same object twice. Its factory only creates
    // a native callback, so capture it before plugins can change the exports
    // and allocate once on first use. ScampServer resolves VM registrations
    // at lookup time (and can return undefined), so keep that lookup eager.
    const clientFactory = api === sp && typeof api._sp3GetCurrentTickId === "function"
      ? api._sp3GetFunctionImplementation.bind(api, sp)
      : null;
    const createWrapperFunction = (className, isStatic, name) => {
      let impl = clientFactory ? null : api._sp3GetFunctionImplementation(sp, className, name);
      return {
        [name]: function (...args) {
          if (clientFactory && impl === null) impl = clientFactory(className, name);

          // For instance methods, bind 'this'. For static, call directly.
          const resWithoutClass = isStatic ? impl(...args) : impl.bind(this)(...args);

          if (resWithoutClass instanceof Promise) {
            // Preserve metadata potentially attached to the Promise object itself
            let tmp = resWithoutClass._sp3ObjectType;

            return new Promise((resolve, reject) => {
              resWithoutClass.then((res) => {
                if (res !== null && typeof res === "object" && tmp &&
                    res._sp3ObjectType === undefined) {
                  res._sp3ObjectType = tmp;
                }
                resolve(wrapObject(res));
              }).catch(reject);
            });
          }

          return wrapObject(resWithoutClass);
        }
      }[name];
    };

    api._sp3RegisterWrapObjectFunction(wrapObject);

    // The walk revisits a child when its parent is ready. Registration then
    // asks again, sometimes with a different spelling. Cache exact names only.
    const bases = new Map();
    function baseOf(name) {
      if (!bases.has(name)) bases.set(name, api._sp3GetBaseClass(name));
      return bases.get(name);
    }
    const classes =
      sortClassesByInheritance(api._sp3ListClasses(), baseOf)
        .map(className => prettifyUpperCase(className));
    const getFunctionAliasName = indexAliases("SP3_FUNCTION_ALIASES", "y");
    const getClassAliasName = indexAliases("SP3_CLASS_ALIASES", "x");

    classes.forEach(className => {
      const baseClassName = prettifyUpperCase(baseOf(className));
      let staticFunctions = api._sp3ListStaticFunctions(className);
      const methods = api._sp3ListMethods(className);

      const staticOverrides = new Set();
      staticFunctions = staticFunctions.filter(f => {
        const replacement = compatibilityConfig.staticRenames[f.toLowerCase()];
        if (replacement) {
          replacement.forEach(r => staticOverrides.add(r));
          return false;
        }
        return true;
      });

      // The "Computed Property Name" trick is used to create a named function dynamically
      const f = {
        [className]: function () {
          throw new Error(`Direct construction of ${className} is not allowed. Use .from() or static methods.`);
        }
      }[className];

      if (baseClassName !== "") {
        f.prototype = Object.create(sp[baseClassName].prototype);
      }

      f.prototype.constructor = f;

      // Register Instance Methods
      methods.concat(methods.map(prettify)).forEach(method => {
        const methodFinal = createWrapperFunction(className, false, method);

        f.prototype[method] = methodFinal;
        f.prototype[getFunctionAliasName(method) || method] = methodFinal;
      });

      // Register Static Functions
      staticFunctions
        .concat(staticFunctions.map(prettify))
        .concat(Array.from(staticOverrides))
        .forEach(staticFunction => {
          const staticFunctionFinal = createWrapperFunction(className, true, staticFunction);

          f[staticFunction] = staticFunctionFinal;
          f[getFunctionAliasName(staticFunction) || staticFunction] = staticFunctionFinal;
        });

      f["from"] = function (obj) {
        if (api._sp3DynamicCast(obj, className)) {
          const resWithClass = Object.create(f.prototype);
          assign(resWithClass, obj);
          return resWithClass;
        }
        return null;
      }

      sp[className] = f;
      sp[getClassAliasName(className) || className] = f;
    });

    compatibilityConfig.uppercaseAliases.forEach(alias => {
      if (sp[alias]) {
        sp[alias.toUpperCase()] = sp[alias];
      }
    });

    return sp;
  }

  return createSkyrimPlatform(api, sp);
};
