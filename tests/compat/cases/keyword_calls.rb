# case extended kw-call-braces
def cost(item = {price: 1}, price: 2)
  item[:price] * 10 + price
end
puts cost({price: 5})
puts cost(price: 5)
puts cost({price: 5}, price: 8)
#=> 52
#=> 15
#=> 58

# case extended kw-call-required
def region(code:)
  code
end
options = {code: "SE"}
begin
  puts region(options)
rescue ArgumentError
  puts "positional"
end
puts region(**options)
#=> positional
#=> SE

# case extended kw-call-rockets
def record(*args, **fields)
  puts args.size, fields.size
  puts fields["name"] if fields.key?("name")
end
record({"name" => "positional"})
record("name" => "keyword", 3 => "number")
#=> 1
#=> 0
#=> 0
#=> 2
#=> keyword

# case extended kw-call-empty-splat
def dimensions(*items, **options)
  items.size * 10 + options.size
end
empty = {}
puts dimensions({})
puts dimensions(**{})
puts dimensions({x: 1}, **empty)
puts dimensions(x: 1, **empty)
#=> 10
#=> 0
#=> 10
#=> 1

# case extended kw-call-nil-splat
def count(*items, **options)
  items.size * 10 + options.size
end
def tally(*items)
  items.size
end
puts count(**nil)
puts count({x: 1}, **nil)
puts count(x: 1, **nil)
puts tally(**nil)
puts tally({x: 1}, **nil)
#=> 0
#=> 10
#=> 1
#=> 0
#=> 1

# case extended kw-call-reject-keywords
def plain(*args, **nil)
  args.length
end
puts plain({flag: true})
puts plain(**{})
begin
  puts plain(flag: true)
rescue ArgumentError
  puts "rejected"
end
#=> 1
#=> 0
#=> rejected

# case extended kw-call-packed
def shipment(*parts, tax: 0)
  parts.length * 100 + parts[1][:cost] + tax
end
parts = ["crate", {cost: 20}]
puts shipment(*parts)
puts shipment(*parts, tax: 4)
puts shipment(*parts, **{})
#=> 220
#=> 224
#=> 220

# case extended kw-call-keyword-rest
def label(id:, kind: "plain", **extra)
  puts id, kind, extra.length, extra[:copy]
end
base = {id: 4, copy: false}
label(**base, kind: "card", id: 8)
puts base[:id], base.length
#=> 8
#=> card
#=> 1
#=> false
#=> 4
#=> 2

# case extended kw-call-positional-fallback
def receipts(*entries)
  puts entries.size
  puts entries[0][:total] unless entries.empty?
end
receipts(total: 7)
receipts(**{total: 8})
receipts(**{})
#=> 1
#=> 7
#=> 1
#=> 8
#=> 0

# case extended kw-call-rest-forward
def target(*args, **options)
  args.size * 10 + options.size
end
def relay(*args)
  target(*args)
end
puts target(on: true)
puts relay(on: true)
#=> 1
#=> 10

# case extended kw-call-forward-all
def lookup(*keys, **filters)
  keys.size * 10 + filters.size
end
def proxy(...)
  lookup(...)
end
puts proxy({id: 1})
puts proxy(id: 1)
puts proxy({id: 1}, active: true)
#=> 10
#=> 1
#=> 11

# case extended kw-call-yield
def events
  yield({rate: 3})
  yield(rate: 3)
  yield({rate: 3}, rate: 7)
end
events do |item = {rate: 1}, rate: 2|
  puts item[:rate] * 10 + rate
end
#=> 32
#=> 13
#=> 37

# case extended kw-call-lambda
read = ->(*values, **options) { values.length * 10 + options.length }
puts read.call({id: 3})
puts read.call(id: 3)
puts read.call(*[{id: 3}], id: 4)
#=> 10
#=> 1
#=> 11

# case extended kw-call-super-forward
class Ledger
  def post(*entries, **options)
    entries.length * 10 + options.length
  end
end
class Audit < Ledger
  def post(*entries, **options)
    super
  end
end
log = Audit.new
puts log.post({tag: 1})
puts log.post(tag: 1)
puts log.post({tag: 1}, tag: 2)
#=> 10
#=> 1
#=> 11

# case extended kw-call-super-explicit
class Base
  def report(*records, **fields)
    records.size * 10 + fields.size
  end
end
class Summary < Base
  def report(**fields)
    puts super(fields)
    puts super(**fields)
  end
end
Summary.new.report(tag: "gift")
#=> 10
#=> 1

# case extended kw-call-send
class Router
  def route(*path, **query)
    path.length * 10 + query.length
  end
end
router = Router.new
puts router.send(:route, {q: 1})
puts router.send(:route, q: 1)
puts router.send(:route, *["home"], **{q: 1})
#=> 10
#=> 1
#=> 11

# case extended kw-call-constructor
class Parcel
  def initialize(item = {weight: 1}, weight: 2)
    @total = item[:weight] * 10 + weight
  end
  def total
    @total
  end
end
puts Parcel.new({weight: 6}).total
puts Parcel.new(weight: 6).total
puts Parcel.new({weight: 6}, weight: 9).total
#=> 62
#=> 16
#=> 69

# case extended kw-call-with-block
def format_row(*cells, **attrs)
  yield(cells.length, attrs.length)
end
format_row({n: 5}) { |size, extras| puts size * 10 + extras }
format_row(n: 5) { |size, extras| puts size * 10 + extras }
#=> 10
#=> 1

# case extended kw-call-method-missing
class Fallback
  def method_missing(name, *args, **keys)
    puts name, args.size, keys.size
  end
end
Fallback.new.ping({x: 1})
Fallback.new.pong(x: 1)
#=> ping
#=> 1
#=> 0
#=> pong
#=> 0
#=> 1

# case extended kw-call-required-positional
def pair(x, **fields)
  x
end
begin
  pair(k: 1)
rescue ArgumentError
  puts "missing positional"
end
puts pair({k: 2})[:k]
#=> missing positional
#=> 2

# case extended kw-super-edited
class BaseRate
  def quote(**fields)
    puts fields[:price], fields[:fee], fields.length
  end
end
class LocalRate < BaseRate
  def quote(price: 4, **extras)
    price += 1
    extras[:fee] = 2
    super
  end
end
LocalRate.new.quote()
LocalRate.new.quote(price: 10, tax: 3)
#=> 5
#=> 2
#=> 2
#=> 11
#=> 2
#=> 3

# case extended kw-super-block
class LabelBase
  def label(x:)
    yield x
  end
end
class LabelChild < LabelBase
  def label(x: 3)
    2.times do |i|
      x += i
      super
    end
  end
end
LabelChild.new.label { |n| puts n }
#=> 3
#=> 4
