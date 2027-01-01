# case extended reflection-local
class Badge
  attr_accessor :label
  def initialize(text)
    @label = text
  end
  def print_label
    @label
  end
  def self.build
    new("label")
  end
end
local = Badge.instance_methods(false)
puts local.size, local.include?(:label), local.include?(:label=)
puts local.include?(:print_label), local.include?(:build)
puts Badge.method_defined?(:initialize), Badge.private_method_defined?(:initialize)
puts Badge.public_instance_methods(false).include?(:initialize)
puts Badge.private_instance_methods(false).include?(:initialize)
puts Badge.new("test").respond_to?(:initialize), Badge.new("test").respond_to?(:initialize, true)
#=> 3
#=> true
#=> true
#=> true
#=> false
#=> false
#=> true
#=> false
#=> true
#=> false
#=> true

# case extended reflection-inherited
module Tag
  def marked
    true
  end
end
class Sheet
  def pages
    1
  end
  def label
    "paper"
  end
end
class Book < Sheet
  include Tag
  def label
    "bound"
  end
end
puts Book.method_defined?("pages"), Book.method_defined?(:pages, false)
puts Book.public_method_defined?(:marked), Book.method_defined?(:marked, nil)
puts Book.instance_methods.count(:label), Book.instance_methods.count(:marked)
puts Book.instance_methods(false).size, Tag.public_instance_methods(false).include?(:marked)
puts Book.protected_method_defined?(:pages)
#=> true
#=> false
#=> true
#=> false
#=> 1
#=> 1
#=> 1
#=> true
#=> false

# case extended reflection-undef
class Parent
  def original
    42
  end
end
class Child < Parent
  alias_method :copy, :original
  undef_method :original
end
class Grandchild < Child
end
puts Child.method_defined?(:original), Grandchild.instance_methods.include?(:original)
puts Child.method_defined?(:copy, false), Grandchild.public_method_defined?(:copy)
puts Child.undefined_instance_methods.include?(:original)
puts Grandchild.undefined_instance_methods.empty?, Grandchild.new.copy
class Child
  def original
    7
  end
end
puts Grandchild.method_defined?(:original), Child.undefined_instance_methods.empty?
#=> false
#=> false
#=> true
#=> true
#=> true
#=> true
#=> 42
#=> true
#=> true

# case extended reflection-singleton
class ParentFactory
  def self.first
    1
  end
end
class Factory < ParentFactory
  def self.second
    2
  end
  def instance_only
    3
  end
end
puts Factory.singleton_methods.include?(:first)
puts Factory.singleton_methods(false).include?(:first)
puts Factory.methods(false).include?(:second), Factory.instance_methods.include?(:second)
item = Factory.new
def item.extra
  4
end
puts item.methods(false).include?(:extra), item.methods(false).include?(:instance_only)
puts item.public_methods(false).include?(:instance_only)
puts Factory.new.singleton_methods.include?(:extra)
#=> true
#=> false
#=> true
#=> false
#=> true
#=> false
#=> true
#=> false

# case extended reflection-capabilities
module Visible
end
puts Visible.respond_to?(:instance_methods), Visible.respond_to?(:method_defined?)
puts Visible.respond_to?(:public_instance_methods), Visible.respond_to?(:undefined_instance_methods)
puts Visible.respond_to?(:instance_method_defined?)
puts Object.new.respond_to?(:instance_methods), Object.new.respond_to?(:methods)
puts Visible.method_defined?("")
#=> true
#=> true
#=> true
#=> true
#=> false
#=> false
#=> true
#=> false

# case extended reflection-conversion
class MethodKey
  def to_str
    "work"
  end
end
class Tools
  def work
    7
  end
end
puts Tools.method_defined?(MethodKey.new)
begin
  Tools.method_defined?(7)
rescue TypeError
  puts "type"
end
begin
  Tools.undefined_instance_methods(false)
rescue ArgumentError
  puts "arity"
end
begin
  Tools.public_method_defined?
rescue ArgumentError
  puts "missing"
end
#=> true
#=> type
#=> arity
#=> missing
